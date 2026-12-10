import { createSignal, createEffect, onCleanup, Show, For } from "solid-js";
import { cam, camNow, device, findKey, listOf, readConfig, setDevice, errText, type Val } from "./state";
import { toast, Button } from "./ui";

// PTZ, only when the camera reports it (InAIIoT.PTZAbility). A thumb joystick: the angle picks one of the 4 ZJ
// directions (3428 PTZType 0, PTZControl 1 up, 2 down, 3 left, 4 right; the camera has no diagonals), the distance
// from the center one of 4 step sizes. Per-camera options (localStorage, by the page's host): invert either axis.
// Presets and cruises (made in the vendor app or here), and the motors' self-check.
//
// No "turn until stopped": Step 360 means a whole turn, so a stop lost or late on the one ZJ session made the camera
// spin a full revolution. Instead the joystick only ever sends SMALL steps, and each one ends by itself. Measured
// live with 34c4 (2026-12-10): the camera ignores Speed for these moves; a pan step lasts about
// 0.05 + 0.3 * sqrt(Step) s (Step 5: 0.72 s, 10: 1.0 s, 20: 1.43 s, 40: 2.15 s), a tilt step about a third of that
// (Step 10: 0.35 s). A new step sent while one runs replaces it and the motion goes on. So while the thumb is held,
// the same step is sent again every ~60 % of its duration (continuous motion); on release nothing more is sent, and
// the camera stops within one step. A stop (PTZControl 0) is still sent as a courtesy, but nothing depends on it.

type Dir = "Right" | "Up" | "Left" | "Down";
const NAMES: Dir[] = ["Right", "Up", "Left", "Down"]; // 90 degree sectors, counterclockwise
const DIR: Record<Dir, string> = { Up: "1", Down: "2", Left: "3", Right: "4" };
const MIN_PX = 4; // no dead zone: this is only how far the thumb must move to give a stable angle
// The bands, easy to tune: `to` is each band's outer edge, as a fraction of the thumb's range. The range starts at
// MIN_PX (where an angle exists), so the first band never disappears on a small joystick. The rings drawn on the
// joystick come from this table too. `step` is the ZJ Step of each move: bigger = faster on average (the motor
// ramps up within a step) but a longer run-on after release (at most one step: 0.5 to 1 s on pan).
const LEVELS = [
  { to: 0.3, step: 2 },
  { to: 0.55, step: 4 },
  { to: 0.8, step: 6 },
  { to: 1, step: 10 },
];
const HYST = 0.15; // of the narrower of the two bands at an edge
// (`!` on LEVELS[...] below: the index is checked, or a band() result, always in range)
const from = (i: number) => (i ? LEVELS[i - 1]!.to : 0);
const width = (i: number) => (i < 0 || i >= LEVELS.length ? 1 : LEVELS[i]!.to - from(i));
const margin = (a: number, b: number) => HYST * Math.min(width(a), width(b)); // hysteresis at the edge between bands a and b
// the band for f, staying in the current one until f is past its edge by the margin
const band = (f: number, cur: number) => {
  if (cur >= 0 && f > from(cur) - margin(cur - 1, cur) && f < LEVELS[cur]!.to + margin(cur, cur + 1)) return cur;
  const i = LEVELS.findIndex((l) => f < l.to);
  return i < 0 ? LEVELS.length - 1 : i;
};
// how long one step runs (ms), from the measurements above; the next one goes out at RESEND of that
const stepMs = (cmd: string, step: number) => (50 + 300 * Math.sqrt(step)) * (cmd == "1" || cmd == "2" ? 0.35 : 1);
const RESEND = 0.6;
const MIN_GAP = 120; // ms: never faster than this (each command waits for its reply anyway)

// invert the x (left/right) or y (up/down) axis
interface PtzOpts { x?: boolean; y?: boolean }
const [allOpts, setAllOpts] = createSignal<Record<string, PtzOpts>>(JSON.parse(localStorage.ptz || "{}")); // { [host]: { x, y } }
const opts = (): PtzOpts => allOpts()[location.host] || {};
export const togglePtzOpt = (k: keyof PtzOpts) => {
  const serial = location.host;
  const all = { ...allOpts(), [serial]: { ...opts(), [k]: !opts()[k] } };
  localStorage.ptz = JSON.stringify(all);
  setAllOpts(all);
};

const q = new URLSearchParams(location.search);
const LOG = q.has("ptzlog"), NO_HALT = q.has("nohalt"); // testing: log the commands / drop the courtesy stop
const ptz = (body: Record<string, string>) => {
  if (LOG) console.debug("ptz", Math.round(performance.now()), JSON.stringify(body));
  return cam()?.call("3428", body).catch((x: unknown) => toast(errText(x), 1));
};
const step = (cmd: string, n: number) => ptz({ PTZType: "0", PTZControl: cmd, Step: String(n), Speed: "4" });
const halt = () => !NO_HALT && ptz({ PTZType: "0", PTZControl: "0", Step: "8", Speed: "8" });

// screen direction -> PTZControl, after the invert options
const command = (dir: Dir) => {
  const o = opts();
  if (o.x && (dir == "Left" || dir == "Right")) dir = dir == "Left" ? "Right" : "Left";
  if (o.y && (dir == "Up" || dir == "Down")) dir = dir == "Up" ? "Down" : "Up";
  return DIR[dir];
};

export function Joystick() {
  // The one wanted state: null (stopped) or { cmd, step }. reconcile() drives the camera toward it: while it is set,
  // one step at a time, the next when the last one is RESEND through its run (or at once for a new direction or
  // size), never while a command is still waiting for its reply; when it is null, nothing more is sent (plus one
  // courtesy stop). A lost or late message can only cost one short step, never a runaway.
  const [want, setWant] = createSignal<{ cmd: string; step: number } | null>(null);
  const [thumb, setThumb] = createSignal<{ x: number; y: number } | null>(null); // { x, y } in px while dragging; null = back in the center
  const [level, setLevel] = createSignal(-1); // the band (with hysteresis); -1 when idle
  let sent: { cmd: string; step: number } | null = null, due = 0, last = 0, busy = false, moving = false;
  let timer: ReturnType<typeof setTimeout> | undefined, base: HTMLDivElement | undefined;
  const reconcile = () => {
    clearTimeout(timer);
    if (busy) return; // runs again when the reply comes
    const t = want(), now = performance.now();
    if (!t) {
      if (moving) { moving = false; sent = null; busy = true; Promise.resolve(halt()).finally(() => { busy = false; reconcile(); }); }
      return;
    }
    const fresh = !sent || sent.cmd != t.cmd || sent.step != t.step;
    const wait = Math.max(last + MIN_GAP, fresh ? 0 : due) - now;
    if (wait > 0) return (timer = setTimeout(reconcile, wait));
    sent = { cmd: t.cmd, step: t.step };
    last = now;
    due = now + stepMs(t.cmd, t.step) * RESEND;
    moving = busy = true;
    Promise.resolve(step(t.cmd, t.step)).finally(() => { busy = false; reconcile(); });
  };
  createEffect(() => { want(); reconcile(); });


  const move = (e: PointerEvent) => {
    if (!base) return;
    const r = base.getBoundingClientRect(), R = r.width / 2;
    let x = e.clientX - r.left - R, y = e.clientY - r.top - R;
    const d = Math.hypot(x, y), k = d > R ? R / d : 1;
    setThumb({ x: x * k, y: y * k });
    if (d < MIN_PX) return; // too close to the center for an angle: keep what is moving (release stops)
    const lv = band(Math.min((d - MIN_PX) / (R - MIN_PX), 1), level());
    setLevel(lv);
    const dir = NAMES[(Math.round(Math.atan2(-y, x) / (Math.PI / 2)) + 4) % 4]!; // (`!`: 0-3)
    setWant({ cmd: command(dir), step: LEVELS[lv]!.step });
  };
  const stop = () => { setThumb(null); setLevel(-1); setWant(null); };
  // stop when the page loses focus or is hidden: a pointerup would never come
  const onHide = () => document.hidden && stop();
  window.addEventListener("blur", stop);
  document.addEventListener("visibilitychange", onHide);
  onCleanup(() => {
    window.removeEventListener("blur", stop);
    document.removeEventListener("visibilitychange", onHide);
    stop();
  });

  return (
    <div class="ptz">
      <div class="joy" ref={base} classList={{ on: !!thumb() }}
        onPointerDown={(e) => { e.currentTarget.setPointerCapture(e.pointerId); move(e); }}
        onPointerMove={(e) => thumb() && move(e)}
        onPointerUp={stop} onPointerCancel={stop} onLostPointerCapture={stop}>
        {/* a ring at each band's outer edge (from LEVELS); the active one is highlighted */}
        <For each={LEVELS}>
          {(l, i) => <b classList={{ on: level() == i() }} style={{ width: `calc(${2 * MIN_PX}px + ${l.to} * (100% - ${2 * MIN_PX}px))` }} />}
        </For>
        <i style={{ transform: `translate(${thumb()?.x || 0}px,${thumb()?.y || 0}px)` }} />
      </div>
    </div>
  );
}

// Presets and cruises from the config (PresetSetting); go to = 3428 PTZType 1, save/delete = 3422 SetCmd 1/2,
// cruise start/stop = 3428 PTZType 2/3. Self-check: 3448 (the motors run to their ends and back).
// (the config's JSON, typed by what is read here)
interface Preset { PresetID?: Val; PresetId?: Val; Name?: string }
interface Cruise { CruiseID?: Val; CruiseName?: string }
export function PtzOptions() {
  const Opt = (p: { label: string; k: keyof PtzOpts }) => (
    <label class="f"><span>{p.label}</span><input type="checkbox" checked={!!opts()[p.k]} onChange={() => togglePtzOpt(p.k)} /></label>
  );
  const presets = () => listOf<Preset>(findKey(device()?.PresetSetting, "PreSets")).filter((p): p is Preset => !!p && (p.PresetID ?? p.PresetId) != null)
    .map((p) => ({ id: String(p.PresetID ?? p.PresetId), name: (p.Name || "").trim() }));
  const cruises = () => listOf<Cruise>(findKey(device()?.PresetSetting, "Cruises")).filter((c): c is Cruise => !!c && c.CruiseID != null)
    .map((c) => ({ id: String(c.CruiseID), name: (c.CruiseName || "").trim() }));
  const [pick, setPick] = createSignal("");
  const cur = () => pick() || presets()[0]?.id || "";
  const reload = async () => setDevice(await readConfig(camNow()));
  const save = async () => {
    const id = prompt("Preset number (1-255):", String(Math.max(0, ...presets().map((p) => +p.id)) + 1));
    if (!id || !(+id >= 1 && +id <= 255)) return;
    const name = prompt("Name:", "Preset " + id);
    if (name == null) return;
    await camNow().call("3422", { SetCmd: "1", PresetID: String(+id), Name: name || "Preset " + id, PicID: "" });
    await reload();
    setPick(String(+id));
    toast("Preset saved");
  };
  const del = async () => {
    if (!cur() || !confirm("Delete preset " + cur() + "?")) return;
    await camNow().call("3422", { SetCmd: "2", PresetID: cur() });
    setPick("");
    await reload();
  };
  const [cruise, setCruise] = createSignal("");
  const label = (x: { id: string; name: string }) => (x.name ? `${x.id}: ${x.name}` : x.id);
  return (
    <>
      <p class="dim">Drag the joystick on the picture: the farther from the center, the faster (4 speeds).</p>
      <Opt label="Invert left/right" k="x" />
      <Opt label="Invert up/down" k="y" />
      <h3>Presets</h3>
      <Show when={presets().length} fallback={<p class="dim">No presets yet.</p>}>
        <label class="f"><span>Preset</span>
          <select onChange={(e) => setPick(e.currentTarget.value)}>
            <For each={presets()}>{(p) => <option value={p.id} selected={p.id == cur()}>{label(p)}</option>}</For>
          </select>
        </label>
      </Show>
      <div class="btns">
        <Show when={presets().length}>
          <Button onClick={() => camNow().call("3428", { PTZType: "1", PresetID: cur() })}>Go to</Button>
        </Show>
        <Button class="g" onClick={save}>Save current position</Button>
        <Show when={presets().length}><Button class="g" onClick={del}>Delete</Button></Show>
      </div>
      <h3>Cruise</h3>
      <Show when={cruises().length} fallback={<p class="dim">No cruises (they are made in the vendor app).</p>}>
        <label class="f"><span>Cruise</span>
          <select onChange={(e) => setCruise(e.currentTarget.value)}>
            <For each={cruises()}>{(c) => <option value={c.id}>{label(c)}</option>}</For>
          </select>
        </label>
        <div class="btns">
          {/* (`!`: inside <Show when={cruises().length}>) */}
          <Button onClick={() => camNow().call("3428", { PTZType: "2", CruiseID: cruise() || cruises()[0]!.id })}>Start</Button>
          <Button class="g" onClick={() => camNow().call("3428", { PTZType: "3" })}>Stop</Button>
        </div>
      </Show>
      <h3>Motors</h3>
      <p class="dim">Self-check: the camera turns to its limits and back, to find its position again (about a minute).</p>
      <div class="btns">
        <Button class="g" onClick={async () => { if (confirm("Run the PTZ self-check?")) { await camNow().call("3448", {}); toast("Self-check started"); } }}>Self-check</Button>
      </div>
    </>
  );
}
