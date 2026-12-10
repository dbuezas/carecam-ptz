// The video settings of each stream, from two sources (same rules as custom_components/carecam/stream.py):
// - ONVIF (onvif.js): resolution, frame rate, bitrate cap, keyframe interval. What the encoders really do, for all
//   three streams. The camera's config (331C) does not follow the sub stream's frame rate and has no "Low" stream.
// - the config (331C Streamers): rate control, smart encoding, codec, and the choices (ResolutionAbility,
//   VideoEncAbility). Also everything else when ONVIF is off or missing: then only the main stream can be checked
//   after a change (the "Low" stream is not shown at all).
// Everything is SET with 3418, whose body needs every field of the stream.
// Each stream: { id, name, raw, src: {field: "onvif"|"config"}, res, codec, fps, kbps, gop, rate, smart, w, h }
// (kbps is the bitrate LEVEL, as 3418 takes it).
import type { Streamer, Val } from "./state";
import type { Encoder } from "./onvif";

export const RES: Record<string, string> = { 4096: "240p", 1: "360p", 2: "480p", 4: "720p", 8: "960p", 16: "1080p", 32: "1200p", 2048: "1440p", 512: "4K" };
const RES_BY_HEIGHT: Record<string, number> = { 240: 4096, 360: 1, 368: 1, 480: 2, 720: 4, 960: 8, 1080: 16, 1088: 16, 1200: 32, 1440: 2048, 2160: 512 };
export const CODEC: Record<string, string> = { 2: "H.264", 4: "H.265" };
const CODEC_BY_NAME: Record<string, number> = { H264: 2, H265: 4 };
// bitrate level -> cap in kbit/s (ONVIF BitrateLimit), measured live; one table for every stream, each clamps it to
// its own range (main 720p: 256-4096, 360p: 96-2048); 14 and up are rejected
export const KBPS: Record<string, number> = { 1: 96, 2: 128, 3: 196, 4: 256, 5: 384, 6: 512, 7: 768, 8: 1024, 9: 1536, 10: 2048, 11: 2560, 12: 3072, 13: 4096 };
const LEVEL_BY_KBPS = Object.fromEntries(Object.entries(KBPS).map(([l, k]) => [k, +l]));
export const NAMES = ["Main", "Sub", "Low"];
// field in the editor -> [name in the config, name in the 3418 body]
export const FIELDS = { res: ["Resolution", "Resolution"], codec: ["EncType", "EncType"], fps: ["FrameRate", "FrameRate"],
  kbps: ["BiteRate", "BitRate"], gop: ["FrameInterval", "FrameInterval"], rate: ["RateType", "RateType"], smart: ["SmartEncFlag", "SmartEncFlag"] } satisfies Record<string, [string, string]>;
export type Field = keyof typeof FIELDS;
// (Object.keys() is typed string[]: these are exactly FIELDS' keys)
export const fieldKeys = () => Object.keys(FIELDS) as Field[];
export interface Stream {
  id: number; name: string; raw: Streamer; src: Partial<Record<Field, "onvif" | "config">>;
  res?: number; codec?: number; fps?: number; kbps?: number; gop?: number; rate?: number;
  smart?: boolean | number; // a number only inside merge()
  w?: number; h?: number;
}

// (`!`: c is one of names' own keys)
export const bits = (mask: Val | undefined, names: Record<string, string>) => Object.keys(names).map(Number).filter((c) => Number(mask) & c).sort((a, b) => a - b).map((c): [number, string] => [c, names[c]!]);

// streamers: the config's Camera.Streamers; encs: onvif encoders() or null
export function merge(streamers: Streamer[] | undefined, encs: Encoder[] | null): Stream[] {
  const ids = new Set([...(streamers || []).map((x) => Number(x.StreamID)), ...(encs || []).map((_, i) => i)]);
  return [...ids].sort((a, b) => a - b).map((id) => {
    const raw = (streamers || []).find((x) => Number(x.StreamID) == id) || {}, e = encs?.[id], s: Stream = { id, name: NAMES[id] || "Stream " + id, raw, src: {} };
    const put = (k: Field, v: number | undefined, src: "onvif" | "config") => { if (v != null && !Number.isNaN(v)) { s[k] = v; s.src[k] = src; } };
    for (const k of fieldKeys()) { const [r] = FIELDS[k]; if (raw[r] != null) put(k, Number(raw[r]), "config"); }
    if (s.src.smart) s.smart = s.smart == 1;
    s.w = Number(raw.Width) || undefined; s.h = Number(raw.Height) || undefined;
    if (e) {
      put("res", RES_BY_HEIGHT[e.h], "onvif");
      put("fps", e.fps || undefined, "onvif");
      put("kbps", LEVEL_BY_KBPS[e.kbps], "onvif");
      put("gop", e.gop || undefined, "onvif");
      if (s.codec == null) put("codec", CODEC_BY_NAME[String(e.codec)], "onvif");
      s.w = e.w; s.h = e.h;
    }
    if (s.src.kbps == "config") s.kbps = Math.max(s.kbps!, 4); // (`!`: put() set it with src.kbps) the main stream's levels 1-4 are one cap (no ONVIF to tell)
    return s;
  }).filter((s) => Object.keys(s.raw).length || s.src.fps); // a stream nobody reports is left out
}

// the 3418 body: the stream's current values, `want` on top; fields the config does not give (the Low stream) get the
// values the camera has on its other streams
export function body(cur: Stream, want: Partial<Record<Field, number | boolean>>) {
  const v = { ...cur, ...want }, raw = cur.raw;
  return {
    StreamID: String(cur.id), Resolution: String(v.res), EncType: String(v.codec ?? 2),
    SmartEncFlag: v.smart == null ? String(raw.SmartEncFlag ?? 0) : v.smart ? "1" : "0",
    Quality: String(raw.Quality ?? 2), FrameRate: String(v.fps), BitRate: String(v.kbps ?? raw.BiteRate),
    RateType: String(v.rate ?? raw.RateType ?? 1), FrameInterval: String(v.gop), CamID: "0",
  };
}

// which changed fields can be checked after a set: anything read from ONVIF, and the config's values of the main
// stream (the config keeps the sub stream's old frame rate)
export const checkable = (s: Stream, k: Field) => s.src[k] == "onvif" || s.id == 0 || k != "fps";
