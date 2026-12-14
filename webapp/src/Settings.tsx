import { createSignal, For, Index, Show, type JSX } from "solid-js";
import { cam, camNow, device, findKey, listOf, readConfig, setDevice, type Config, type Val } from "./state";
import { Editor, Check, Num, Pick, Row, Button, toast, cached, remember, type Json } from "./ui";
import { PtzOptions } from "./Ptz";
import { setLens } from "./Lens";
import { encoders } from "./onvif";
import { addonReq, AddonError, type AddonConf } from "./addon";
import Backup from "./Backup";
import { groupPorts } from "./ports";
import { merge, body, checkable, bits, fieldKeys, RES, CODEC, KBPS, type Field, type Stream } from "./video";

// Every setting is one ZJ command; its current value comes from the config (331c), read again for each tab.
// Each tab is an Editor: a flat object of the values it shows, and a save() that sends the command of each value
// that changed (see custom_components/carecam/*.py for where each one comes from).
const one = (v: unknown) => String(v) == "1";
const changed = (d: Record<string, unknown>, old: Record<string, unknown>) => Object.keys(d).filter((k) => d[k] !== old[k]);
const camCfg = async () => { const c = await readConfig(camNow()); setDevice(c); return c; };
const inner = (c: Config, type: number) =>
  listOf<{ AIIoTType?: Val; OpenFlag?: Val }>(findKey(c.InAIIoT, "IoTS")).find((i) => String(i?.AIIoTType) == String(type));
const iotSet = (type: number, on: boolean) => camNow().call("3432", { AIIoTType: String(type), AIIoTID: "0", OpenFlag: on ? "1" : "0" });

const imageLoad = async () => {
  const c = (await camCfg()).Camera || {};
  return {
    ir: Number(c.IRRedMode) || 0,
    inv: Number(c.InversionType) || 1, // 0 (never set) is the normal picture
    wdr: one(c.WDRMode),
    lens: +(c.Sensor?.CurrentLenID ?? 0),
    lenses: +(c.Sensor?.MaxLenCount || 1),
    osd: one(c.OSDCustomSwitch),
    name: c.OSDName || "",
    pos: Number(c.OSDPosition) || 0,
  };
};
type ImageData = Awaited<ReturnType<typeof imageLoad>>;
const imageSave = async (want: Json, have: Json | undefined) => {
  // the camera's config is untyped JSON at the Editor's boundary: back to this tab's shape
  const d = want as unknown as ImageData, old = have as unknown as ImageData | undefined;
  if (!old) throw new Error("Not loaded"); // (cannot happen: the Editor sets have with want; the old JS threw here too)
  for (const k of changed(d, old)) {
    if (k == "ir") await camNow().call("342E", { IRRedMode: d.ir });
    if (k == "inv") await camNow().call("341A", { Inversion: d.inv, CamID: 0 });
    if (k == "wdr") await camNow().call("346E", { Status: d.wdr ? 1 : 0 });
    if (k == "lens") await setLens(d.lens); // also updates the lens buttons on the picture
    if (k == "osd") await camNow().call("34D0", { DisplayFlag: d.osd ? 1 : 0, OSDType: 1 }, { noReply: true }); // no reply
    if (k == "name") await camNow().call("341C", { Position: d.pos, Name: d.name });
  }
};
function Image() {
  return (
    <Editor id="Image" load={imageLoad} save={imageSave}>
      {(want, b) => {
        // the camera's config is untyped JSON at the Editor's boundary (the Editor renders this only once it is loaded)
        const d = () => want() as unknown as ImageData;
        return (
        <>
          <Show when={d().lenses > 1}>
            <Pick label="Lens" num b={b("lens")} options={[[0, "Wide"], [1, "Tele"]]} />
          </Show>
          <Pick label="Night vision" num b={b("ir")} options={[[0, "Auto"], [1, "Auto, no lamp"], [2, "Full color"], [3, "Natural"], [4, "Infrared"]]} />
          <Pick label="Orientation" num b={b("inv")} options={[[1, "Normal"], [2, "Flip"], [4, "Mirror"], [8, "Flip + mirror"]]} />
          <Check label="Wide dynamic range" b={b("wdr")} />
          <Check label="Show name on video" b={b("osd")} />
          <Row label="Name on video" b={b("name")}><input maxLength={31} value={d().name} onChange={(e) => b("name")[1](e.currentTarget.value)} /></Row>
        </>
        );
      }}
    </Editor>
  );
}

// Video settings of each stream: the values come from ONVIF and the config (video.ts), every change is one 3418.
// The camera answers OK even to values it does not support and keeps its own, so after each set both sources are read
// again: a changed value that did not stick throws, and the Editor then reloads what the camera really has.
const streams = async () => {
  const [c, encs] = await Promise.all([camCfg(), encoders().catch(() => null)]); // no ONVIF: the config alone
  return merge(c.Camera?.Streamers, encs);
};
type VideoData = { s: Stream[] };
// the camera's config is untyped JSON at the Editor's boundary
const videoLoad = async () => ({ s: await streams() }) as unknown as Json;
const videoSave = async (want: Json, have: Json | undefined) => {
  // the camera's config is untyped JSON at the Editor's boundary: back to this tab's shape
  const d = want as unknown as VideoData, old = have as unknown as VideoData | undefined;
  if (!old) throw new Error("Not loaded"); // (cannot happen: the Editor sets have with want; the old JS threw here too)
  for (const [i, s] of d.s.entries()) {
    const o = old.s[i]!, keys = fieldKeys().filter((k) => s[k] !== o[k]); // (`!`: d is old with values changed: the same streams)
    if (!keys.length) continue;
    await camNow().call("3418", body(o, Object.fromEntries(keys.map((k) => [k, s[k]]))));
    const now: Partial<Stream> = (await streams()).find((x) => x.id == s.id) || {};
    const lost = keys.filter((k) => checkable(s, k) && now[k] !== s[k]);
    if (lost.length) throw new Error("This camera does not support that (" + lost.join(", ") + ")");
  }
};
function Video() {
  return (
    <Editor id="Video" load={videoLoad} save={videoSave}>
      {(want, b) => {
        // the camera's config is untyped JSON at the Editor's boundary (the Editor renders this only once it is loaded)
        const d = () => want() as unknown as VideoData;
        return (
        <>
          {/* Index, not For: a changed value must not rebuild the stream's rows (a slider would lose the finger or the
              keyboard focus); `s` is a getter of the stream's current values */}
          <Index each={d().s}>
            {(s, i) => {
              const at = (k: Field) => b("s", i, k), has = (k: Field) => s()[k] != null;
              const res = () => bits(s().raw.ResolutionAbility, RES), codec = () => bits(s().raw.VideoEncAbility, CODEC);
              return (
                <>
                  <h3>{s().name} stream (profile{s().id})</h3>
                  <Show when={res().length > 1} fallback={<Row label="Resolution">{s().w && s().h ? `${s().w}x${s().h}` : RES[String(s().res)]}</Row>}>
                    <Pick label="Resolution" num b={at("res")} options={res()} />
                  </Show>
                  <Show when={codec().length > 1} fallback={<Row label="Codec">{CODEC[String(s().codec)] || "code " + s().codec}</Row>}>
                    <Pick label="Codec" num b={at("codec")} options={codec()} />
                  </Show>
                  <Show when={has("fps")}><Num label="Frame rate (fps)" range min={1} max={30} b={at("fps")} /></Show>
                  <Show when={has("kbps")}><Pick label="Bitrate cap" num b={at("kbps")} options={Object.entries(KBPS).map(([l, k]): [number, string] => [+l, k + " kbit/s"])} /></Show>
                  <Show when={has("rate")}><Pick label="Rate control" num b={at("rate")} options={[[0, "CBR"], [1, "VBR"]]} /></Show>
                  <Show when={has("gop")}><Num label="Keyframe every (frames)" min={1} max={400} b={at("gop")} /></Show>
                  <Show when={has("smart")}><Check label="Smart encoding" b={at("smart")} /></Show>
                </>
              );
            }}
          </Index>
          <p class="dim">
            A keyframe is a full picture; the frames between only carry what changed. Few keyframes (e.g. every 2 s of
            frames) leave far more bitrate for detail. A resolution above the sensor's own (often 720p) is only upscaled.
            A setting this camera does not support goes back to its real value. The video restarts after a change.
          </p>
        </>
        );
      }}
    </Editor>
  );
}

const audioLoad = async () => {
  const cfg = await camCfg();
  const c = cfg.Camera || {};
  return { vol: Number(c.Volumn) || 0, video: one(c.CamStatus), mic: one(c.MicroPhoneStatus) };
};
type AudioData = Awaited<ReturnType<typeof audioLoad>>;
const audioSave = async (want: Json, have: Json | undefined) => {
  // the camera's config is untyped JSON at the Editor's boundary: back to this tab's shape
  const d = want as unknown as AudioData, old = have as unknown as AudioData | undefined;
  if (!old) throw new Error("Not loaded"); // (cannot happen: the Editor sets have with want; the old JS threw here too)
  for (const k of changed(d, old)) {
    if (k == "vol") await camNow().call("34B0", { Volume: d.vol });
    if (k == "video") await camNow().call("341E", { Status: d.video ? "1" : "0", CamID: "0" });
    if (k == "mic") await camNow().call("3434", { Status: d.mic ? "1" : "0", CamID: "0" });
  }
};
function Audio() {
  const [sounds, setSounds0] = createSignal<string[]>(cached<string[]>("sounds") ?? []);
  const setSounds = (l: string[]) => setSounds0(remember("sounds", l));
  const [sound, setSound] = createSignal("");
  camNow().call<{ SoundList?: ({ Name?: string } | null)[] }>("34A0", { SoundType: 0 })
    .then((b) => setSounds((b.SoundList || []).map((s) => s?.Name).filter((n): n is string => Boolean(n))), () => {});
  return (
    <>
      <Editor id="Audio" load={audioLoad} save={audioSave}>
        {(_, b) => (
          <>
            <Num label="Speaker volume" range min={0} max={100} b={b("vol")} />
            <Check label="App video" b={b("video")} />
            <Check label="App audio" b={b("mic")} />
            <p class="dim">App video and app audio only switch the vendor app's stream; RTSP (this page) keeps working.
              The camera applies the speaker volume only with the speaker-volume-works add-on (then 0 silences everything, voice prompts too); without it every sound plays at full level.</p>
          </>
        )}
      </Editor>
      <Show when={sounds().length}>
        <h3>Sounds</h3>
        <label class="f"><span>Sound</span>
          <select onChange={(e) => setSound(e.currentTarget.value)}>
            <For each={sounds()}>{(s) => <option value={s}>{s}</option>}</For>
          </select>
        </label>
        <div class="btns">
          <Button class="g" onClick={() => camNow().call("34A4", { CtrlType: "1", Name: sound() || sounds()[0] }, { noReply: true })}>Play</Button>
        </div>
      </Show>
    </>
  );
}

const detectionLoad = async () => {
  const c = await camCfg(), ab = (k: string) => String(findKey(c.InAIIoT, k)) != "0";
  return {
    motion: one(inner(c, 1000)?.OpenFlag), hasMotion: ab("MotionAbility"),
    led: one(inner(c, 1008)?.OpenFlag), hasLed: ab("StatusLampAbility"),
  };
};
type DetectionData = Awaited<ReturnType<typeof detectionLoad>>;
const detectionSave = async (want: Json, have: Json | undefined) => {
  // the camera's config is untyped JSON at the Editor's boundary: back to this tab's shape
  const d = want as unknown as DetectionData, old = have as unknown as DetectionData | undefined;
  if (!old) throw new Error("Not loaded"); // (cannot happen: the Editor sets have with want; the old JS threw here too)
  for (const k of changed(d, old)) {
    if (k == "motion") await iotSet(1000, d.motion);
    if (k == "led") await iotSet(1008, d.led);
  }
};
function Detection() {
  return (
    <Editor id="Detection" load={detectionLoad} save={detectionSave}>
      {(want, b) => {
        // the camera's config is untyped JSON at the Editor's boundary (the Editor renders this only once it is loaded)
        const d = () => want() as unknown as DetectionData;
        return (
        <>
          <Show when={d().hasMotion}><Check label="Motion detection" b={b("motion")} /></Show>
          <Show when={d().hasLed}><Check label="Status LED" b={b("led")} /></Show>
          <Show when={!d().hasMotion && !d().hasLed}><p class="dim">Nothing to set on this camera.</p></Show>
        </>
        );
      }}
    </Editor>
  );
}

// The tabs whose values the configuration backup keeps: the same load and save as the tabs use.
export const SECTIONS: { id: string; load: () => Promise<Json>; save: (want: Json, have: Json | undefined) => Promise<unknown> }[] = [
  { id: "Image", load: imageLoad, save: imageSave },
  { id: "Video", load: videoLoad, save: videoSave },
  { id: "Audio", load: audioLoad, save: audioSave },
  { id: "Detection", load: detectionLoad, save: detectionSave },
];

const two = (n: number) => String(n).padStart(2, "0");
const CARD: Record<string, string> = { 0: "No card", 1: "Normal", 2: "No card", 3: "Error" };

// What each CareCam port is for, by "proto port", for the Device tab. The page lists every open port from the kernel
// (carecam_ws /ports); these are only the labels.
const PORT_LABEL: Record<string, string> = {
  "tcp 23": "telnet, root, CVE-2026-51405",
  "tcp 80": "web server and API",
  "tcp 843": "vendor channel, answers CVE probes",
  "tcp 1300": "root command channel, CVE-2026-51402",
  "tcp 6688": "ONVIF and JPEG snapshot, CVE-2026-51404",
  "tcp 8554": "RTSP",
  "tcp 8699": "P2P rendezvous (hole-punch)",
  "tcp 9876": "network config get/set, no login",
  "tcp 16668": "control channel (apps, Home Assistant)",
  "udp 3702": "ONVIF discovery",
  "udp 5012": "device search, leaks serial/MAC, no login",
  "udp 8000": "media (RTP)",
  "udp 8002": "media (RTP)",
  "udp 16658": "network config get/set, no login",
  "udp 19966": "network config get/set, no login",
  "udp 67": "DHCP",
  "udp 5353": "mDNS .local",
  "mdnsrelay udp": "mDNS relay, one-shot queries",
};
// which add-on or process a program belongs to, by its process name (so even a random port of it gets an owner)
const FIRMWARE = "Camera firmware";
const PROG_LABEL: Record<string, string> = {
  apollo: FIRMWARE, noodles: FIRMWARE, carecam_ws: "Web app", inetd: "telnet",
  localonlyd: "local-only add-on", lightsd: "lights-only-when-watched add-on", repeaterd: "Wi-Fi repeater add-on",
  dhcpfwd: "Wi-Fi repeater add-on", mdnsrelay: "Wi-Fi repeater add-on", hostapd: "Wi-Fi repeater add-on",
};

// The open ports, from carecam_ws GET /ports: "proto port program" lines, grouped by owner (ports.ts).
function Ports() {
  const rows = cached<string[]>("ports");
  const [ports, setPorts] = createSignal<string[] | null>(rows ?? null);
  if (!rows)
    fetch("/ports").then((r) => (r.ok ? r.text() : "")).then((t) => {
      const ls = t.split("\n").map((l) => l.trim()).filter(Boolean);
      setPorts(remember("ports", ls));
    }).catch(() => {});
  return (
    <Show when={ports()?.length}>
      <h3>Open ports</h3>
      <table class="ports"><tbody><For each={groupPorts(ports() ?? [], PROG_LABEL, PORT_LABEL, FIRMWARE)}>{(g) => <>
        <tr><th colspan="2" class="grp">{g.title}</th></tr>
        <For each={g.rows}>{(r) => <tr><td>{r.port}</td><td>{r.use}</td></tr>}</For>
      </>}</For></tbody></table>
      <p class="dim">Every port open to the network, as the camera itself lists them, grouped by the add-on or process
        that opened it.</p>
    </Show>
  );
}

function Device() {
  // replies of 3472 (network), 344E (SD card), 343E (time): strings, as the page reads them
  type Status = Partial<Record<string, string>>;
  type St = { net?: Status; sd?: Status; time?: Status };
  const [st, setSt0] = createSignal<St>(cached<St>("status") ?? {});
  const setSt = (v: St) => setSt0(remember("status", v));
  const refresh = () => {
    const c = camNow();
    Promise.all(["3472", "344E", "343E"].map((m) => c.call<Status>(m, {}).catch((): Status => ({})))).then(([net, sd, time]) => setSt({ net, sd, time }));
  };
  refresh();
  const rows = () => {
    const d = device()?.Device || {}, { net = {}, sd = {}, time = {} } = st();
    const r: [string, string | undefined][] = [["Model", d.DevModel], ["Firmware", d.DevVersion], ["Camera time", (time.Time || "").trim()]];
    if (net.SSID) r.push(["WiFi", `${net.SSID}${net.Signal != null ? ` (signal ${net.Signal} %)` : ""}`]);
    r.push(["IP", net.IPAddr], ["MAC", net.MacAddr]);
    r.push(["SD card", (CARD[String(sd.CardStatus)] || "Unknown") + (Number(sd.TotalSize) ? ` (${sd.FreeSize} of ${sd.TotalSize} MB free)` : "")]);
    r.push(["RTSP", `rtsp://admin:admin123456@${location.hostname}:8554/profile0`]);
    return r.filter((x) => x[1]);
  };
  const setClock = async () => {
    const d = new Date();
    await camNow().call("343C", {
      Time: `${d.getFullYear()}-${two(d.getMonth() + 1)}-${two(d.getDate())} ${two(d.getHours())}:${two(d.getMinutes())}:${two(d.getSeconds())}`,
      SyncFlag: "1", Zone: String(-d.getTimezoneOffset() * 60), DstUseFlag: "0", Area: "", TimeMode: "0",
    });
    toast("Time set");
    refresh();
  };
  const reboot = async () => {
    if (!confirm("Reboot the camera? Video and this page come back after about 30 s.")) return;
    await camNow().call("3412", { ChannelID: 0 }, { noReply: true });
    toast("Rebooting...");
  };
  return (
    <>
      <table><tbody><For each={rows()}>{(r) => <tr><td>{r[0]}</td><td>{r[1]}</td></tr>}</For></tbody></table>
      <div class="btns">
        <Button class="g" onClick={setClock}>Set time from this computer</Button>
        <Button class="d" onClick={reboot}>Reboot</Button>
      </div>
      <AddonSwitch name="wifi-repeater" title="Wi-Fi repeater" />
      <AddonSwitch name="lights-only-when-watched" title="Lights only when watched"
        note="At night the infrared light stays off while no one watches the video and nothing is recorded to the SD card. It comes on a few seconds after someone starts watching." />
      <AddonSwitch name="local-only" title="Local-only mode (blocks the internet)"
        note="The camera's own programs cannot reach the internet: no cloud, no phone-home, no internet time (set the clock above). Everything on the local network keeps working, the Wi-Fi repeater's clients too." />
      <LightPins />
      <Ports />
      <Backup />
    </>
  );
}

// An add-on's config file (key=value lines), through addon.ts. `conf` is null while the add-on is not installed (GET answers 404: a cached copy is dropped, the
// add-on was removed). The file on the camera is the truth: each reply replaces `conf`.
function addonConf(name: string) {
  const [conf, setConf0] = createSignal<AddonConf | null>(cached("addon:" + name) ?? null);
  const setConf = (c: AddonConf | null) => setConf0(remember("addon:" + name, c));
  const req = async (body?: string) => {
    try { setConf(await addonReq(name, body)); } catch (x) { if (x instanceof AddonError && x.status == 404) setConf(null); throw x; }
  };
  void req().catch(() => {});
  return { conf, req };
}

// An add-on's on/off switch, shown only if the add-on is installed; the switch is put back to the file after each save.
function AddonSwitch(p: { name: string; title: string; note?: string }) {
  const { conf, req } = addonConf(p.name);
  const on = () => conf()?.enabled != "0"; // a missing key means on
  return (
    <Show when={conf()}>
      <h3>{p.title}</h3>
      <Row label="On">
        <input type="checkbox" checked={on()}
          onChange={(e) => { const el = e.currentTarget; void req("enabled=" + (el.checked ? 1 : 0)).catch((x) => toast(String(x))).then(() => (el.checked = on())); }} />
      </Row>
      <Show when={p.note}><p class="dim">{p.note}</p></Show>
    </Show>
  );
}

// The light pins panel (lights-only-when-watched add-on): sets the light pins by hand. lightsd runs the command
// within 0.1 s and writes the pins' state back, so the panel reads the file again shortly after. A row shows only
// when lightsd wrote its pin (this camera has no white LED).
function LightPins() {
  const { conf, req } = addonConf("light-pins");
  const [busy, setBusy] = createSignal(false);
  const send = async (cmd: string) => {
    setBusy(true);
    try {
      await req(`cmd=${cmd}\n`);
      await new Promise((r) => setTimeout(r, cmd.startsWith("cut") ? 600 : 300));
      await req();
    } catch (x) { toast(String(x)); }
    setBusy(false);
  };
  const b = (label: string, cmd: string) => <button disabled={busy()} onClick={() => void send(cmd)}>{label}</button>;
  const state = (s?: string) => <span class="dim">{s == "held" ? "off (no one watching)" : s}</span>;
  return (
    <Show when={conf()?.ir_pin || conf()?.cut_pins}>
      <h3>Light pins</h3>
      <Show when={conf()?.ir_pin}>
        <Row label={`Infrared LEDs (GPIO ${conf()?.ir_pin})`}><span>{b("On", "ir_on")} {b("Off", "ir_off")} {state(conf()?.ir)}</span></Row>
      </Show>
      <Show when={conf()?.cut_pins}>
        <Row label={`IR-cut filter (GPIO ${conf()?.cut_pins})`}><span>{b("Night (out)", "cut_night")} {b("Day (in)", "cut_day")} {state(conf()?.cut)}</span></Row>
      </Show>
      <div class="btns"><button disabled={busy()} onClick={() => void req().catch((x) => toast(String(x)))}>Refresh</button></div>
      <p class="dim">Sets the lights by hand, whatever the day/night mode. The camera changes them again at its next
        day/night switch or mode change. While no one watches, lights-only-when-watched keeps the infrared off.</p>
    </Show>
  );
}

const TABS: Record<string, () => JSX.Element> = { Image, Video, Audio, Detection, PTZ: PtzOptions, Device };

// The settings panel (a side panel on wide screens, a bottom sheet on phones); only its pane scrolls.
export default function Settings(p: { ptz: boolean }) {
  const tabs = () => Object.keys(TABS).filter((t) => t != "PTZ" || p.ptz);
  const [tab, setTab] = createSignal<string>(localStorage.tab || "Image");
  const cur = () => (tabs().includes(tab()) ? tab() : "Image");
  const pick = (t: string) => { setTab(t); localStorage.tab = t; };
  return (
    <aside class="panel">
      <nav><For each={tabs()}>{(t) => <button classList={{ on: cur() == t }} onClick={() => pick(t)}>{t}</button>}</For></nav>
      <div class="pane"><Show when={cam() && cur()} keyed>{(t) => TABS[t]?.()}</Show></div>
    </aside>
  );
}
