// SHA-1 of a byte array (Uint8Array -> Uint8Array(20)). The page runs on plain http from the camera's LAN address,
// not a secure context, so crypto.subtle is not there (same reason as aes.js). Only used for ONVIF's password digest.
// (`!` in this function: every index is within the padded message or the 80-word schedule)
export function sha1(msg: Uint8Array): Uint8Array {
  const ml = msg.length, n = ((ml + 8) >> 6) + 1, w = new Uint32Array(n * 16);
  for (let i = 0; i < ml; i++) w[i >> 2]! |= msg[i]! << (24 - (i & 3) * 8);
  w[ml >> 2]! |= 0x80 << (24 - (ml & 3) * 8);
  w[n * 16 - 1] = ml * 8;
  let [a, b, c, d, e] = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0];
  const x = new Uint32Array(80), rol = (v: number, s: number) => (v << s) | (v >>> (32 - s));
  for (let o = 0; o < w.length; o += 16) {
    for (let t = 0; t < 80; t++) x[t] = t < 16 ? w[o + t]! : rol(x[t - 3]! ^ x[t - 8]! ^ x[t - 14]! ^ x[t - 16]!, 1);
    let [A, B, C, D, E] = [a, b, c, d, e];
    for (let t = 0; t < 80; t++) {
      const f = t < 20 ? (B & C) | (~B & D) : t < 40 ? B ^ C ^ D : t < 60 ? (B & C) | (B & D) | (C & D) : B ^ C ^ D;
      const k = t < 20 ? 0x5a827999 : t < 40 ? 0x6ed9eba1 : t < 60 ? 0x8f1bbcdc : 0xca62c1d6;
      const T = (rol(A, 5) + f + E + k + x[t]!) >>> 0;
      E = D; D = C; C = rol(B, 30) >>> 0; B = A; A = T;
    }
    a = (a + A) >>> 0; b = (b + B) >>> 0; c = (c + C) >>> 0; d = (d + D) >>> 0; e = (e + E) >>> 0;
  }
  const out = new Uint8Array(20);
  [a, b, c, d, e].forEach((v, i) => { out[i * 4] = v >>> 24; out[i * 4 + 1] = v >>> 16; out[i * 4 + 2] = v >>> 8; out[i * 4 + 3] = v; });
  return out;
}
