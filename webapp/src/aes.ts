// AES-128-CBC with PKCS#7 padding, in plain JS (FIPS-197). The camera's own page is plain http on a LAN address,
// which is not a secure context: browsers offer no crypto.subtle there. Small messages only (ZJ commands), so a
// simple byte-wise implementation is fast enough.
// (`!` in this file: every index is into a fixed-size table or block, always in range)

// S-box and its inverse, computed once from GF(2^8) inverses + the affine map
const S = new Uint8Array(256), SI = new Uint8Array(256);
{
  const exp = new Uint8Array(256), log = new Uint8Array(256);
  for (let i = 0, x = 1; i < 256; i++) { exp[i] = x; log[x] = i; x ^= (x << 1) ^ (x & 0x80 ? 0x11b : 0); x &= 255; }
  for (let i = 0; i < 256; i++) {
    const inv = i ? exp[(255 - log[i]!) % 255]! : 0;
    let s = inv;
    for (let k = 1; k < 5; k++) s ^= ((inv << k) | (inv >> (8 - k))) & 255;
    S[i] = s ^ 0x63;
    SI[S[i]!] = i;
  }
}
const xt = (a: number) => ((a << 1) ^ (a & 0x80 ? 0x1b : 0)) & 255;
const mul = (a: number, b: number) => { let r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; };

// 11 round keys of 16 bytes
function expand(key: Uint8Array) {
  const w = new Uint8Array(176);
  w.set(key);
  for (let i = 16, rc = 1; i < 176; i += 4) {
    let t: ArrayLike<number> = w.slice(i - 4, i);
    if (i % 16 == 0) { t = [S[t[1]!]! ^ rc, S[t[2]!]!, S[t[3]!]!, S[t[0]!]!]; rc = xt(rc); }
    for (let k = 0; k < 4; k++) w[i + k] = w[i - 16 + k]! ^ t[k]!;
  }
  return w;
}

function encBlock(w: Uint8Array, b: Uint8Array) {
  for (let i = 0; i < 16; i++) b[i]! ^= w[i]!;
  for (let r = 1; r <= 10; r++) {
    const s = new Uint8Array(16);
    for (let c = 0; c < 4; c++) for (let row = 0; row < 4; row++) s[c * 4 + row] = S[b[((c + row) % 4) * 4 + row]!]!; // SubBytes + ShiftRows
    if (r < 10) for (let c = 0; c < 4; c++) { // MixColumns
      const [a0 = 0, a1 = 0, a2 = 0, a3 = 0] = s.subarray(c * 4, c * 4 + 4); // (defaults for the type only: always 4 bytes)
      s[c * 4] = xt(a0) ^ xt(a1) ^ a1 ^ a2 ^ a3;
      s[c * 4 + 1] = a0 ^ xt(a1) ^ xt(a2) ^ a2 ^ a3;
      s[c * 4 + 2] = a0 ^ a1 ^ xt(a2) ^ xt(a3) ^ a3;
      s[c * 4 + 3] = xt(a0) ^ a0 ^ a1 ^ a2 ^ xt(a3);
    }
    for (let i = 0; i < 16; i++) b[i] = s[i]! ^ w[r * 16 + i]!;
  }
}

function decBlock(w: Uint8Array, b: Uint8Array) {
  for (let i = 0; i < 16; i++) b[i]! ^= w[160 + i]!;
  for (let r = 9; r >= 0; r--) {
    const s = new Uint8Array(16);
    for (let c = 0; c < 4; c++) for (let row = 0; row < 4; row++) s[((c + row) % 4) * 4 + row] = SI[b[c * 4 + row]!]!; // inverse ShiftRows + SubBytes
    for (let i = 0; i < 16; i++) s[i]! ^= w[r * 16 + i]!;
    if (r > 0) for (let c = 0; c < 4; c++) { // inverse MixColumns
      const [a0 = 0, a1 = 0, a2 = 0, a3 = 0] = s.slice(c * 4, c * 4 + 4); // (defaults for the type only: always 4 bytes)
      s[c * 4] = mul(a0, 14) ^ mul(a1, 11) ^ mul(a2, 13) ^ mul(a3, 9);
      s[c * 4 + 1] = mul(a0, 9) ^ mul(a1, 14) ^ mul(a2, 11) ^ mul(a3, 13);
      s[c * 4 + 2] = mul(a0, 13) ^ mul(a1, 9) ^ mul(a2, 14) ^ mul(a3, 11);
      s[c * 4 + 3] = mul(a0, 11) ^ mul(a1, 13) ^ mul(a2, 9) ^ mul(a3, 14);
    }
    b.set(s);
  }
}

// key, iv: 16 bytes each. A cipher object: { encrypt(bytes), decrypt(bytes) }; decrypt throws on bad padding.
export type Cipher = { encrypt(p: Uint8Array): Uint8Array; decrypt(c: Uint8Array): Uint8Array };
export function aes128cbc(key: Uint8Array, iv: Uint8Array): Cipher {
  const w = expand(key);
  return {
    encrypt(p) {
      const n = 16 - (p.length % 16), out = new Uint8Array(p.length + n);
      out.set(p);
      out.fill(n, p.length);
      let prev = iv;
      for (let o = 0; o < out.length; o += 16) {
        const b = out.subarray(o, o + 16);
        for (let i = 0; i < 16; i++) b[i]! ^= prev[i]!;
        encBlock(w, b);
        prev = b;
      }
      return out;
    },
    decrypt(c) {
      if (!c.length || c.length % 16) throw new Error("bad AES length");
      const out = new Uint8Array(c);
      for (let o = out.length - 16; o >= 0; o -= 16) {
        const b = out.subarray(o, o + 16);
        decBlock(w, b);
        const prev = o ? c.subarray(o - 16, o) : iv;
        for (let i = 0; i < 16; i++) b[i]! ^= prev[i]!;
      }
      const n = out[out.length - 1]!;
      if (n < 1 || n > 16) throw new Error("bad AES padding");
      return out.subarray(0, out.length - n);
    },
  };
}
