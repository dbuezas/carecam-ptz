// ONVIF, only to READ the video encoders' real settings. The camera's own config (331C) does not follow some changes
// (checked live: after a 3418 on the sub stream its frame rate there stays the old one, and the third "Low" stream is
// not in it at all), while ONVIF's GetVideoEncoderConfigurations shows what the encoders really do.
// The page speaks HTTP to the camera's ONVIF server through the bridge (/onvif -> port 6688), one request per
// connection, with a WS-Security password digest (SHA-1, see sha1.ts). Settings are still SET with 3418.
// Not every camera may have ONVIF on: every caller falls back to the config when this fails.
import { wsBase } from "./zj";
import { sha1 } from "./sha1";
import { RTSP_USER, RTSP_PASS } from "./rtsp";

const b64 = (bytes: Uint8Array) => btoa(String.fromCharCode(...bytes));
const enc = new TextEncoder();

function security(user: string, pass: string) {
  const nonce = crypto.getRandomValues(new Uint8Array(16));
  const created = new Date().toISOString().replace(/\.\d+Z$/, "Z");
  const digest = sha1(new Uint8Array([...nonce, ...enc.encode(created + pass)]));
  return `<s:Header><Security xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd">` +
    `<UsernameToken><Username>${user}</Username>` +
    `<Password Type="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordDigest">${b64(digest)}</Password>` +
    `<Nonce EncodingType="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary">${b64(nonce)}</Nonce>` +
    `<Created xmlns="http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd">${created}</Created>` +
    `</UsernameToken></Security></s:Header>`;
}

// one SOAP request to the media service; resolves with the response body text
export function onvifCall(body: string, { timeout = 5000 } = {}) {
  const xml = `<?xml version="1.0" encoding="UTF-8"?><s:Envelope xmlns:s="http://www.w3.org/2003/05/soap-envelope" ` +
    `xmlns:trt="http://www.onvif.org/ver10/media/wsdl" xmlns:tt="http://www.onvif.org/ver10/schema">` +
    `${security(RTSP_USER, RTSP_PASS)}<s:Body>${body}</s:Body></s:Envelope>`;
  const data = enc.encode(xml);
  const head = enc.encode(`POST /onvif/media_service HTTP/1.0\r\nHost: 127.0.0.1\r\n` +
    `Content-Type: application/soap+xml; charset=utf-8\r\nContent-Length: ${data.length}\r\nConnection: close\r\n\r\n`);
  return new Promise<string>((resolve, reject) => {
    const ws = new WebSocket(wsBase() + "/onvif");
    ws.binaryType = "arraybuffer";
    const parts: ArrayBuffer[] = [];
    let done = false;
    const finish = (err?: Error) => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      try { ws.close(); } catch {}
      if (err) return reject(err);
      const text = new TextDecoder().decode(new Uint8Array(parts.flatMap((p) => [...new Uint8Array(p)])));
      const status = Number((text.match(/^HTTP\/\d\.\d (\d+)/) || [])[1]);
      const resBody = text.slice(text.indexOf("\r\n\r\n") + 4);
      if (status != 200) return reject(new Error(`ONVIF: HTTP ${status || "no reply"}`));
      resolve(resBody);
    };
    const timer = setTimeout(() => finish(new Error("ONVIF: no reply")), timeout);
    ws.onopen = () => ws.send(new Uint8Array([...head, ...data]));
    ws.onmessage = (e) => {
      parts.push(e.data);
      // HTTP/1.0 + Connection: close: the reply ends when the server closes; Content-Length ends it sooner
      const sofar = parts.reduce((n, p) => n + p.byteLength, 0), text = new TextDecoder().decode(parts[0]);
      const len = Number((text.match(/content-length:\s*(\d+)/i) || [])[1]), hl = text.indexOf("\r\n\r\n");
      if (len && hl > 0 && sofar >= hl + 4 + len) finish();
    };
    ws.onclose = () => finish();
    ws.onerror = () => finish(new Error("ONVIF: cannot connect"));
  });
}

const tag = (x: string, name: string) => (x.match(new RegExp(`<(?:\\w+:)?${name}>([^<]*)<`)) || [])[1];

// The encoders, in token order (V_ENC_000 = profile0 = StreamID 0, ...): { w, h, fps, kbps, gop, codec }
export interface Encoder { token: string; w: number; h: number; fps: number; kbps: number; gop: number; codec: string | undefined }
export async function encoders() {
  const xml = await onvifCall("<trt:GetVideoEncoderConfigurations/>");
  const out: Encoder[] = [];
  for (const m of xml.matchAll(/<(?:\w+:)?Configurations\b[^>]*token="([^"]+)"[^>]*>([\s\S]*?)<\/(?:\w+:)?Configurations>/g)) {
    const x = m[2]!; // (`!` here and on m[1]: both groups always take part in a match)
    out.push({ token: m[1]!, w: Number(tag(x, "Width")), h: Number(tag(x, "Height")), fps: Number(tag(x, "FrameRateLimit")),
      kbps: Number(tag(x, "BitrateLimit")), gop: Number(tag(x, "GovLength")), codec: tag(x, "Encoding") });
  }
  out.sort((a, b) => (a.token < b.token ? -1 : 1));
  return out;
}
