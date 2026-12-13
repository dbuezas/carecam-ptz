// RTSP client over the carecam_ws WebSocket bridge (path /rtsp -> the camera's own 127.0.0.1:8554).
// TCP interleaved: OPTIONS, DESCRIBE (Digest or Basic auth, as the server asks), SETUP of the video track with
// interleaved=0-1, PLAY, and GET_PARAMETER keepalives within the session timeout. RTP H.264 (RFC 6184: single NAL,
// STAP-A, FU-A) is put back together into Annex B access units with SPS/PPS in front of every key frame (from the
// stream, else from the SDP's sprop-parameter-sets), in the frame shape the players in sinks.js take:
// { codec: "h264", key, data, w, h, fps }.
import { md5 } from "./md5";
import { spsSize, type Frame } from "./codec";
import type { Law } from "./audio";

// an RTSP reply: status, headers (names in lower case), body
interface Res { status: number; h: Record<string, string>; body: string }

const te = new TextEncoder(), td = new TextDecoder("latin1");
const hex = (b: number[]) => b.map((v) => v.toString(16).padStart(2, "0")).join("");
const H = (s: string) => hex(md5(s));
const START = new Uint8Array([0, 0, 0, 1]);
const b64 = (s: string) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));

// The camera's RTSP login: its public factory defaults (the same for every unit of this model)
export const RTSP_USER = "admin", RTSP_PASS = "admin123456";

export class Rtsp {
  url: string;
  buf: Uint8Array;
  cseq: number;
  waiting: Map<number, { resolve: (r: Res) => void; reject: (e: Error) => void }>;
  ws?: WebSocket;
  alive?: ReturnType<typeof setInterval>;
  dead?: boolean;
  session?: string;
  auth?: (method: string, url: string) => string;
  authTried?: boolean;
  onClose?: (err: Error) => void;
  onFrame?: (f: Frame) => void;
  onSound?: (data: Uint8Array, law: Law) => void;
  law?: Law; // the sound track's G.711 law, once it is set up
  pt?: number; // the video's RTP payload type
  sps?: Uint8Array;
  pps?: Uint8Array;
  w?: number; // picture size, from the SPS
  h?: number;
  nals?: Uint8Array[]; // the access unit being collected
  fu?: Uint8Array[] | null; // the FU-A NAL being collected
  ts?: number;
  lastSeq?: number;
  lastTs?: number;
  broken?: boolean;
  dt?: number; // average RTP ticks per frame

  constructor(path: string) {
    this.url = "rtsp://127.0.0.1:8554/" + path; // what the camera sees: the bridge connects locally
    this.buf = new Uint8Array(0);
    this.cseq = 0;
    this.waiting = new Map(); // cseq -> { resolve, reject }
  }

  open(url: string) {
    return new Promise<void>((resolve, reject) => {
      const ws = (this.ws = new WebSocket(url));
      ws.binaryType = "arraybuffer";
      ws.onopen = () => resolve();
      ws.onerror = () => reject(new Error("Cannot reach the camera's bridge (" + url + ")"));
      ws.onclose = () => this.fail(new Error("Video connection closed"));
      ws.onmessage = (e) => this.data(new Uint8Array(e.data));
    });
  }

  close() {
    clearInterval(this.alive);
    if (this.ws?.readyState == 1 && this.session) this.send("TEARDOWN", this.url, {}).catch(() => {});
    if (this.ws) { this.ws.onclose = null; this.ws.close(); }
    this.fail(new Error("Closed"));
  }

  fail(err: Error) {
    if (this.dead) return;
    this.dead = true;
    clearInterval(this.alive);
    for (const w of this.waiting.values()) w.reject(err);
    this.waiting.clear();
    this.onClose?.(err);
  }

  // RTSP replies and '$' interleaved RTP packets share the stream
  // (`!` below: each byte read is inside a length checked just before)
  data(chunk: Uint8Array) {
    let all = chunk;
    if (this.buf.length) { all = new Uint8Array(this.buf.length + chunk.length); all.set(this.buf); all.set(chunk, this.buf.length); }
    let o = 0;
    for (;;) {
      if (all.length - o < 4) break;
      if (all[o] == 0x24) { // $ channel len16
        const n = (all[o + 2]! << 8) | all[o + 3]!;
        if (all.length - o < 4 + n) break;
        if (all[o + 1] == 0) this.rtp(all.subarray(o + 4, o + 4 + n));
        else if (all[o + 1] == 2) this.sound(all.subarray(o + 4, o + 4 + n));
        o += 4 + n;
        continue;
      }
      let e = -1; // end of the headers
      for (let i = o; i + 3 < all.length; i++) if (all[i] == 13 && all[i + 1] == 10 && all[i + 2] == 13 && all[i + 3] == 10) { e = i; break; }
      if (e < 0) { if (all.length - o > 65536) return this.ws?.close(); break; }
      const head = td.decode(all.subarray(o, e)), lines = head.split("\r\n"), h: Record<string, string> = {};
      for (const l of lines.slice(1)) { const k = l.indexOf(":"); if (k > 0) h[l.slice(0, k).trim().toLowerCase()] = l.slice(k + 1).trim(); }
      const len = +(h["content-length"] || 0);
      if (all.length - e - 4 < len) break;
      const body = td.decode(all.subarray(e + 4, e + 4 + len));
      o = e + 4 + len;
      const statusLine = lines[0] ?? ""; // split() always gives one
      if (!statusLine.startsWith("RTSP/")) continue; // a request from the server: ignored
      const w = this.waiting.get(Number(h.cseq));
      if (w) { this.waiting.delete(Number(h.cseq)); w.resolve({ status: Number(statusLine.split(" ")[1]), h, body }); }
    }
    this.buf = o < all.length ? all.slice(o) : new Uint8Array(0);
  }

  send(method: string, url: string, headers: Record<string, string>): Promise<Res> {
    const cseq = ++this.cseq;
    let t = `${method} ${url} RTSP/1.0\r\nCSeq: ${cseq}\r\nUser-Agent: carecam-web\r\n`;
    if (this.auth) t += "Authorization: " + this.auth(method, url) + "\r\n";
    if (this.session) t += "Session: " + this.session + "\r\n";
    for (const k in headers) t += `${k}: ${headers[k]}\r\n`;
    const p = new Promise<Res>((resolve, reject) => this.waiting.set(cseq, { resolve, reject }));
    if (this.dead || !this.ws || this.ws.readyState != 1) return Promise.reject(new Error("Not connected"));
    this.ws.send(te.encode(t + "\r\n"));
    return p;
  }

  // a request; a 401 sets up Digest or Basic from WWW-Authenticate and tries once more
  async req(method: string, url: string, headers: Record<string, string> = {}) {
    let r = await this.send(method, url, headers);
    if (r.status == 401 && !this.authTried) {
      this.authTried = true;
      const a = r.h["www-authenticate"] || "";
      if (/^Digest/i.test(a)) {
        const realm = /realm="([^"]*)"/.exec(a)?.[1] || "", nonce = /nonce="([^"]*)"/.exec(a)?.[1] || "";
        const ha1 = H(`${RTSP_USER}:${realm}:${RTSP_PASS}`);
        this.auth = (m, u) => `Digest username="${RTSP_USER}", realm="${realm}", nonce="${nonce}", uri="${u}", response="${H(`${ha1}:${nonce}:${H(`${m}:${u}`)}`)}"`;
      } else {
        const basic = "Basic " + btoa(`${RTSP_USER}:${RTSP_PASS}`);
        this.auth = () => basic;
      }
      r = await this.send(method, url, headers);
    }
    if (r.status != 200) throw new Error(`RTSP ${method}: ${r.status}`);
    return r;
  }

  // Start the video, and the sound if the camera has a G.711 track. onFrame gets one Annex B access unit at a time,
  // onSound each sound packet's samples.
  async play(onFrame: (f: Frame) => void, onSound?: (data: Uint8Array, law: Law) => void) {
    await this.req("OPTIONS", this.url);
    const d = await this.req("DESCRIBE", this.url, { Accept: "application/sdp" });
    const base = d.h["content-base"] || d.h["content-location"] || this.url + "/";
    // the video section of the SDP: its control URL, payload type, and the parameter sets
    const sec = d.body.split(/\r?\n(?=m=)/).find((s) => s.startsWith("m=video"));
    if (!sec) throw new Error("No video in the camera's SDP");
    if (!/H264/i.test(sec)) throw new Error("This page plays H.264 only: " + (/rtpmap:\d+ (\S+)/.exec(sec)?.[1] || "?"));
    const ctl = /a=control:(\S+)/.exec(sec)?.[1] || "";
    const track = /^rtsp:/i.test(ctl) ? ctl : ctl == "*" || !ctl ? this.url : base.replace(/\/?$/, "/") + ctl;
    this.pt = +(/^m=video \d+ \S+ (\d+)/.exec(sec)?.[1] ?? 96);
    const sprop = /sprop-parameter-sets=([^;\s]+)/.exec(sec)?.[1];
    if (sprop) for (const s of sprop.split(",")) { try { this.param(b64(s)); } catch {} }
    const s = await this.req("SETUP", track, { Transport: "RTP/AVP/TCP;unicast;interleaved=0-1" });
    const sess = s.h.session || "";
    this.session = sess.split(";")[0];
    const timeout = +(/timeout=(\d+)/.exec(sess)?.[1] || 60);
    this.onFrame = onFrame;
    // the sound: the camera's G.711 track (PCMU here) on interleaved channels 2-3 of the same session; a camera
    // without one, or one that refuses it, just plays without sound
    const snd = d.body.split(/\r?\n(?=m=)/).find((x) => x.startsWith("m=audio"));
    const law: Law | undefined = snd && /PCMU\/8000|^m=audio \d+ \S+ 0\b/i.test(snd) ? "ulaw" : snd && /PCMA\/8000|^m=audio \d+ \S+ 8\b/i.test(snd) ? "alaw" : undefined;
    if (snd && law) {
      const actl = /a=control:(\S+)/.exec(snd)?.[1] || "";
      const atrack = /^rtsp:/i.test(actl) ? actl : base.replace(/\/?$/, "/") + actl;
      try {
        await this.req("SETUP", atrack, { Transport: "RTP/AVP/TCP;unicast;interleaved=2-3" });
        this.law = law;
        this.onSound = onSound;
      } catch { /* no sound */ }
    }
    await this.req("PLAY", this.url, { Range: "npt=0.000-" });
    // keepalive well within the session timeout; a refused one ends the connection (the owner reconnects)
    this.alive = setInterval(() => this.send("GET_PARAMETER", this.url, {}).catch(() => {}), Math.max(5, timeout / 3) * 1000);
  }

  param(n: Uint8Array) {
    const t = n[0]! & 31; // (`!`: an empty one gives undefined & 31 = 0, as before)
    if (t == 7) { this.sps = n; try { Object.assign(this, spsSize(n)); } catch {} }
    else if (t == 8) this.pps = n;
  }

  // One sound RTP packet: its payload is the G.711 samples
  sound(p: Uint8Array) {
    if (p.length < 12 || !this.law) return;
    let o = 12 + (p[0]! & 15) * 4;
    if (p[0]! & 16) o += 4 + ((p[o + 2]! << 8) | p[o + 3]!) * 4; // header extension
    const end = p[0]! & 32 ? p.length - p[p.length - 1]! : p.length; // padding
    if (o < end) this.onSound?.(p.slice(o, end), this.law);
  }

  // One RTP packet (RFC 3550 header, RFC 6184 payload)
  // (`!` below: p has its 12 header bytes, pl at least one byte; a bad extension length reads undefined, as in JS)
  rtp(p: Uint8Array) {
    if (p.length < 12 || (p[1]! & 127) != this.pt) return;
    let o = 12 + (p[0]! & 15) * 4;
    if (p[0]! & 16) o += 4 + ((p[o + 2]! << 8) | p[o + 3]!) * 4; // header extension
    let end = p.length;
    if (p[0]! & 32) end -= p[end - 1]!; // padding
    if (o >= end) return;
    const ts = ((p[4]! << 24) | (p[5]! << 16) | (p[6]! << 8) | p[7]!) >>> 0, seq = (p[2]! << 8) | p[3]!, marker = p[1]! & 128;
    if (this.nals?.length && ts != this.ts) this.flush(); // a new picture without the last one's marker
    if (this.lastSeq != null && seq != ((this.lastSeq + 1) & 0xffff)) { this.fu = null; this.broken = true; } // lost packets (cannot happen on TCP, but be safe)
    this.lastSeq = seq;
    this.ts = ts;
    this.nals ||= [];
    const pl = p.subarray(o, end), type = pl[0]! & 31;
    if (type >= 1 && type <= 23) this.nals.push(pl.slice());
    else if (type == 24) { // STAP-A: 16-bit sizes
      for (let i = 1; i + 2 <= pl.length; ) {
        const n = (pl[i]! << 8) | pl[i + 1]!;
        i += 2;
        if (n && i + n <= pl.length) this.nals.push(pl.slice(i, i + n));
        i += n;
      }
    } else if (type == 28) { // FU-A
      const fh = pl[1] ?? 0; // (a 1-byte FU-A: no flags, as undefined & n is 0 in JS)
      if (fh & 128) this.fu = [new Uint8Array([(pl[0]! & 0xe0) | (fh & 31)]), pl.slice(2)];
      else if (this.fu) this.fu.push(pl.slice(2));
      if (fh & 64 && this.fu) {
        const all = new Uint8Array(this.fu.reduce((s, x) => s + x.length, 0));
        this.fu.reduce((at, x) => (all.set(x, at), at + x.length), 0);
        this.nals.push(all);
        this.fu = null;
      }
    }
    if (marker) this.flush();
  }

  // one access unit -> Annex B, SPS/PPS in front of a key frame
  flush() {
    const nals = this.nals || [];
    this.nals = [];
    if (!nals.length) return;
    let key = false, hasSps = false, hasPps = false, vcl = false;
    for (const n of nals) {
      const t = n[0]! & 31; // (`!`: NAL units are never empty)
      if (t == 7 || t == 8) { this.param(n); t == 7 ? (hasSps = true) : (hasPps = true); }
      if (t == 5) key = true;
      if (t >= 1 && t <= 5) vcl = true;
    }
    if (!vcl) return; // parameter sets alone: kept for the next key frame
    if (this.broken) { if (!key) return; this.broken = false; }
    const list = key ? [...(hasSps || !this.sps ? [] : [this.sps]), ...(hasPps || !this.pps ? [] : [this.pps]), ...nals] : nals;
    const data = new Uint8Array(list.reduce((s, n) => s + 4 + n.length, 0));
    list.reduce((at, n) => (data.set(START, at), data.set(n, at + 4), at + 4 + n.length), 0);
    // frame rate from the 90 kHz RTP clock (a running average)
    if (this.lastTs != null) {
      const d = (this.ts! - this.lastTs) >>> 0; // (`!`: rtp() sets ts before any flush)
      if (d > 0 && d < 90000) this.dt = this.dt ? this.dt * 0.9 + d * 0.1 : d;
    }
    this.lastTs = this.ts;
    this.onFrame?.({ codec: "h264", key, data, w: this.w || 1280, h: this.h || 720, fps: this.dt ? 90000 / this.dt : 25 });
  }
}
