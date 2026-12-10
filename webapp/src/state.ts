import { createSignal, createEffect, createRoot } from "solid-js";
import { Zj, type ZjError } from "./zj";

// A value in the camera's JSON: mostly strings, sometimes numbers
export type Val = string | number;
// One stream in Camera.Streamers (see video.ts)
export type Streamer = Partial<Record<string, Val>>;
// The config (331c), typed by what the page reads from it (the camera's JSON: not checked at run time)
export interface Config {
  Device?: { DevModel?: string; DevVersion?: string };
  Camera?: {
    OSDName?: string; OSDCustomSwitch?: Val; OSDPosition?: Val; IRRedMode?: Val; InversionType?: Val; WDRMode?: Val;
    Volumn?: Val; CamStatus?: Val; MicroPhoneStatus?: Val;
    Sensor?: { MaxLenCount?: Val; CurrentLenID?: Val };
    Streamers?: Streamer[];
  };
  InAIIoT?: { PTZAbility?: Val }; // and more, read with findKey()
  PresetSetting?: unknown; // read with findKey()
}
export interface Auth { t: string } // the owner token

// The one source of truth: the login { t: owner token } or null. The page asks for the token at sign in and keeps
// it in sessionStorage, or localStorage with "Remember me"; it is never part of the page itself.
const isAuth = (v: unknown): v is Auth => !!v && typeof v == "object" && "t" in v && typeof v.t == "string";
const load = () => { try { const v: unknown = JSON.parse(localStorage.cam || sessionStorage.cam || "null"); return isAuth(v) ? v : null; } catch { return null; } };
export const [auth, setAuthSignal] = createSignal(load());
export const [loginError, setLoginError] = createSignal("");

export function setAuth(a: Auth | null, remember?: boolean) {
  localStorage.removeItem("cam");
  sessionStorage.removeItem("cam");
  if (a) (remember ? localStorage : sessionStorage).setItem("cam", JSON.stringify(a));
  setAuthSignal(a);
}

// Open a connection and log in; a refused token throws an error with .fatal set (retrying cannot help).
export async function connect(a: Auth) {
  const c = new Zj();
  try {
    await c.open();
    await c.login(a.t);
    return c;
  } catch (x) {
    c.close();
    throw x;
  }
}

// The whole config (331c): Device, Camera, PresetSetting, InAIIoT. The camera ignores ConfType and sends all.
export const readConfig = (c: Zj) => c.call<Config>("331C", { Items: [{ ConfType: 2, Sign: 0 }] });

// The first value stored under `key` anywhere in a reply (the config's nesting differs between blocks)
export function findKey(o: unknown, key: string): unknown {
  if (!o || typeof o != "object") return undefined;
  if (!Array.isArray(o) && key in o) return (o as Record<string, unknown>)[key]; // (`in` does not narrow a string key)
  for (const v of Object.values(o)) { const f = findKey(v, key); if (f != null) return f; }
  return undefined;
}

// The command connection. Wanted: a logged-in connection whenever auth is set. reconcile() is the one place that
// moves the real state toward that; it runs when auth changes, when the connection drops, when a retry timer fires
// and when the page becomes visible again. A refused token signs out at once; anything else is retried with backoff
// (1, 2, 4 ... 10 s): the camera drops about 1 login in 5 at random, and another client's login can end ours.
export const [cam, setCam] = createSignal<Zj | null>(null);
export const [device, setDevice] = createSignal<Config | null>(null); // the config read at login: { Device, Camera, ... }
export const [loggedIn, setLoggedIn] = createSignal(false); // the token was accepted (once is enough: video follows)
export const [connError, setConnError] = createSignal("");
export const [visible, setVisible] = createSignal(!document.hidden);
export const backoff = (fails: number) => Math.min(1000 * 2 ** fails, 10000);
// the connection being made or in use: for auth `a`; gone once closed; d once logged in
interface Conn { a: Auth; gone?: boolean; d?: Zj; close(): void }
let conn: Conn | null = null, timer: ReturnType<typeof setTimeout> | 0 = 0, fails = 0;
function reconcile() {
  const a = auth();
  if (conn && conn.a !== a) { conn.close(); conn = null; setCam(null); setDevice(null); setLoggedIn(false); }
  if (!a || conn || timer || document.hidden) return;
  const c: Conn = (conn = { a, close() { this.gone = true; this.d?.close(); } });
  connect(a).then(
    (d) => {
      if (c.gone) return d.close();
      c.d = d; fails = 0;
      d.onClose = () => { if (!c.gone) { conn = null; setCam(null); later(); } };
      setCam(d); setLoggedIn(true); setConnError("");
      readConfig(d).then((cfg) => !c.gone && setDevice(cfg), () => {});
    },
    (err: unknown) => {
      if (c.gone) return;
      conn = null;
      const x: ZjError = err instanceof Error ? err : new Error(String(err));
      if (x.fatal) { setLoginError(x.message); setAuth(null); } else { setConnError(x.message); later(); }
    },
  );
}
const later = () => { timer = setTimeout(() => { timer = 0; reconcile(); }, backoff(fails++)); };
export const reconnect = () => { clearTimeout(timer); timer = 0; fails = 0; reconcile(); }; // the Reconnect button
document.addEventListener("visibilitychange", () => { setVisible(!document.hidden); if (!document.hidden) reconnect(); });
createRoot(() => createEffect(reconcile));

// The connection, for an action that needs it now: an Error (shown by the caller) when there is none
export function camNow() {
  const c = cam();
  if (!c) throw new Error("Not connected");
  return c;
}
// An error's message (anything thrown or rejected)
export const errText = (x: unknown) => (x instanceof Error ? x.message : String(x));
// A list found in a reply (findKey), typed by what the page reads from its items (the camera's JSON: not checked);
// anything that is not a list is an empty one
export const listOf = <T,>(v: unknown): (T | null | undefined)[] => (Array.isArray(v) ? v : []);
