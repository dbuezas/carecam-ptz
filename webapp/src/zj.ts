// ZJ / TRAS (the CareCam command protocol, TCP 16668) over the carecam_ws WebSocket bridge (path /zj).
// Frame: 8-byte header 23 24 | METHOD hi lo | body length (u16 big endian) | 0x30 plain / 0x31 AES | 00, then
// JSON {METHOD, SEQID, BODY}. The login (3114) goes in plain text with UserToken = the owner token; its reply
// gives the session's AES-128-CBC key and IV (EncKey / EncLoad), used for everything after it. Before that, key =
// IV = the first 16 bytes of the token. The reply to METHOD m is m + 1; the camera sends a heartbeat (0000, empty
// body) every 15 s. Same as custom_components/carecam/protocol.py, see decode/PROTOCOL.md.
// AES is aes.js (plain JS): the camera's page is plain http on a LAN address, where browsers have no crypto.subtle.
import { aes128cbc, type Cipher } from "./aes";

// A reply's BODY, as the camera sends it
export type Reply = Record<string, unknown>;
// code: the camera's CODE when it refused a command; fatal: a refused login (retrying cannot help)
export type ZjError = Error & { code?: unknown; fatal?: boolean };
interface Waiter { method: string; expect: string; resolve: (b: Reply) => void; reject: (e: Error) => void; timer?: ReturnType<typeof setTimeout> }

const te = new TextEncoder(), td = new TextDecoder();
const hex4 = (n: number) => n.toString(16).toUpperCase().padStart(4, "0");

export const wsBase = () => {
  const q = new URLSearchParams(location.search).get("ws");
  return "ws://" + (q || location.host);
};

export class Zj {
  buf: Uint8Array;
  waiting: Waiter[];
  chain: Promise<unknown>;
  seq: number;
  ws?: WebSocket;
  alive?: ReturnType<typeof setInterval>;
  dead?: boolean;
  aes?: Cipher;
  onClose?: (err: Error) => void;

  constructor() {
    this.buf = new Uint8Array(0);
    this.waiting = []; // { expect, resolve, reject, timer }
    this.chain = Promise.resolve(); // one command at a time, like the Python session
    this.seq = 1;
  }

  open(url = wsBase() + "/zj") {
    return new Promise<void>((resolve, reject) => {
      const ws = (this.ws = new WebSocket(url));
      ws.binaryType = "arraybuffer";
      ws.onopen = () => resolve();
      ws.onerror = () => reject(new Error("Cannot reach the camera's bridge (" + url + ")"));
      ws.onclose = () => this.fail(new Error("Connection closed"));
      ws.onmessage = (e) => this.data(new Uint8Array(e.data));
    });
  }

  close() {
    clearInterval(this.alive);
    if (this.ws) { this.ws.onclose = null; this.ws.close(); }
    this.fail(new Error("Closed"));
  }

  fail(err: Error) {
    if (this.dead) return;
    this.dead = true;
    clearInterval(this.alive);
    for (const w of this.waiting.splice(0)) { clearTimeout(w.timer); w.reject(err); }
    this.onClose?.(err);
  }

  setKey(keyStr: string, ivStr: string) {
    this.aes = aes128cbc(te.encode(keyStr).slice(0, 16), te.encode(ivStr).slice(0, 16));
  }

  // The bridge forwards TCP chunks as they come: reassemble frames from the byte stream
  // (`!` below: the loop checks there are at least 8 bytes at o)
  data(chunk: Uint8Array) {
    const all = new Uint8Array(this.buf.length + chunk.length);
    all.set(this.buf);
    all.set(chunk, this.buf.length);
    let o = 0;
    while (all.length - o >= 8) {
      const n = (all[o + 4]! << 8) | all[o + 5]!;
      if (all.length - o < 8 + n) break;
      const method = hex4((all[o + 2]! << 8) | all[o + 3]!), enc = all[o + 6]!, body = all.slice(o + 8, o + 8 + n);
      this.frame(method, enc, body);
      o += 8 + n;
    }
    this.buf = all.slice(o);
  }

  frame(method: string, enc: number, body: Uint8Array) {
    if (!body.length) return; // heartbeat
    let plain = body;
    if (enc == 0x31) {
      try { if (!this.aes) return; plain = this.aes.decrypt(body); } catch { return; }
    }
    let j: { CODE?: unknown; BODY?: Reply }; // the camera's JSON
    try { j = JSON.parse(td.decode(plain)); } catch { return; }
    const i = this.waiting.findIndex((w) => w.expect == method);
    if (i < 0) return; // a push, or a late reply: ignored, like the Python client
    const [w] = this.waiting.splice(i, 1);
    if (!w) return; // cannot happen: i >= 0
    clearTimeout(w.timer);
    if (j.CODE != null && String(j.CODE) != "0") w.reject(Object.assign(new Error(`${w.method} refused (CODE ${j.CODE})`), { code: j.CODE }));
    else w.resolve(j.BODY || {});
  }

  send(method: string, body: Reply, plain: boolean) {
    let p: Uint8Array = te.encode(JSON.stringify({ METHOD: method, SEQID: String(this.seq++), BODY: body }));
    if (!plain) {
      if (!this.aes) throw new Error("Not connected"); // login() sets the key before anything is sent
      p = this.aes.encrypt(p);
    }
    const f = new Uint8Array(8 + p.length);
    f.set([0x23, 0x24, parseInt(method.slice(0, 2), 16), parseInt(method.slice(2), 16), p.length >> 8, p.length & 255, plain ? 0x30 : 0x31, 0]);
    f.set(p, 8);
    if (this.dead || !this.ws || this.ws.readyState != 1) throw new Error("Not connected");
    this.ws.send(f);
  }

  // One command, after the previous one finished; resolves with the reply's BODY. noReply: commands the camera
  // applies without answering (34a4 play sound, 34d0 OSD flag) are only sent.
  // T: the shape of the reply's BODY as the page reads it (the camera's JSON: not checked at run time).
  call<T extends object = Reply>(method: string, body: Reply = {}, { noReply = false, plain = false, timeout = 6000 } = {}): Promise<T> {
    method = method.toUpperCase();
    const run = async (): Promise<Reply> => {
      if (this.dead) throw new Error("Not connected");
      const reply = !noReply && new Promise<Reply>((resolve, reject) => {
        const w: Waiter = { method, expect: hex4(parseInt(method, 16) + 1), resolve, reject };
        w.timer = setTimeout(() => {
          this.waiting.splice(this.waiting.indexOf(w), 1);
          reject(new Error(method + ": no reply"));
        }, timeout);
        this.waiting.push(w);
      });
      await this.send(method, body, plain);
      return reply || {}; // false when noReply
    };
    const r = this.chain.then(run, run);
    this.chain = r.catch(() => {});
    return r as Promise<T>; // see T above
  }

  // Log in with the owner token. A refused token throws an error with .fatal (retrying cannot help).
  async login(token: string) {
    const boot = token.slice(0, 16);
    this.setKey(boot, boot);
    let b: Reply;
    try {
      b = await this.call("3114", { UserToken: token, OsType: "1", SDKVersion: "50663936", EncType: "49", EncKey: boot, EncLoad: boot }, { plain: true });
    } catch (x) {
      if (x instanceof Error) {
        const e: ZjError = x;
        if (e.code != null) e.fatal = true, e.message = "The camera refused this owner token (CODE " + e.code + ")";
      }
      throw x;
    }
    if (b.EncKey && b.EncLoad) this.setKey(String(b.EncKey), String(b.EncLoad));
    // a cheap read now and then: a dead session fails it (then the owner's onClose reconnects)
    this.alive = setInterval(() => this.call("34C4", {}).catch(() => this.ws?.close()), 20000);
  }
}
