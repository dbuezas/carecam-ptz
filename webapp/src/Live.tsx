import { createSignal, createEffect, onCleanup, Show, For, type ParentProps } from "solid-js";
import { loggedIn, connError, visible, backoff, errText } from "./state";
import { Rtsp } from "./rtsp";
import { wsBase } from "./zj";
import { webcodecsSink, mseSink, type SinkEvents } from "./sinks";
import { DigitalPTZ } from "./digital-ptz";
import { Icon } from "./ui";
import { paramSets, type Frame } from "./codec";
import { SoundPlayer } from "./audio";

// Live video: the camera's own RTSP server, spoken by the page over the bridge (rtsp.ts); frames go to a WebCodecs or
// MSE sink (sinks.ts).
// Wanted state: logged in, playing, page visible, a stream chosen. One effect builds the pipeline (bridge connection,
// RTSP session, sink) from it and tears it down when any of it changes; the stream stops while the page is hidden.
// Self-healing: when the pipeline dies (connection closed, no frame for 3 s, decoder/MSE error) it is torn down and
// the effect runs again after a backoff (1, 2, 4 ... 10 s; reset by the first picture), by bumping `attempt`.
// A key frame whose parameter sets (SPS/PPS) differ from the last one means the camera changed the stream's format
// (resolution, smart encoding, codec: from Settings, Home Assistant or the app): the decoder is set up for the old one
// and garbles the picture, so the sink is told (reformat: same decoder, new setup). A new sink each time would ask
// for a new decoder each time, and a phone has very few hardware ones: after a few quick changes Chrome on Android
// hung the whole tab. The RTSP session itself goes on.
// The picture zooms and pans with gestures (digital-ptz.ts); props.children are overlays (the PTZ joystick).
// Sound: off at each page load (a browser plays sound only after a click); the speaker button makes the player, and
// the stream's sound packets go to it while it exists (audio.ts). If none comes, the stats say so.
// the camera's three RTSP streams (same lens, three qualities)
const STREAMS: [path: string, name: string][] = [["profile0", "Main"], ["profile1", "Sub"], ["profile2", "Low"]];

// the SPS and PPS of a key frame (VPS too for H.265), as one string to compare

export default function Live(props: ParentProps) {
  const [stream, setStream] = createSignal<string>(STREAMS.some((x) => x[0] == localStorage.stream) ? localStorage.stream : "profile0");
  const [playing, setPlaying] = createSignal<boolean | number>(localStorage.playing != "0"); // the Play button sets 0 / 1
  const [attempt, setAttempt] = createSignal(0);
  const [status, setStatus] = createSignal("");
  const [stats, setStats] = createSignal("");
  const [mode, setMode] = createSignal("video");
  const [player, setPlayer] = createSignal<SoundPlayer | null>(null);
  const toggleSound = () => {
    const p = player();
    if (p) { p.close(); setPlayer(null); return; }
    const n = new SoundPlayer();
    setPlayer(n);
    void n.resume();
  };
  onCleanup(() => player()?.close());
  // full screen: the browser's state (Fullscreen API), or, where a page cannot go full screen (iPhone), a CSS one
  const [full, setFull] = createSignal(false);
  const onFs = () => setFull(document.fullscreenElement == stage);
  document.addEventListener("fullscreenchange", onFs);
  onCleanup(() => {
    document.removeEventListener("fullscreenchange", onFs);
  });
  const toggleFull = () => stage?.requestFullscreen
    ? (document.fullscreenElement ? document.exitFullscreen() : stage.requestFullscreen()).catch(() => setFull(!full()))
    : setFull(!full());
  let canvas: HTMLCanvasElement | undefined, video: HTMLVideoElement | undefined;
  let stage: HTMLDivElement | undefined, view: HTMLDivElement | undefined, tf: HTMLDivElement | undefined, ptz: DigitalPTZ | undefined;

  // digital zoom on whichever element shows the picture, its zoom kept per camera
  createEffect(() => {
    const el = mode() == "canvas" ? canvas : video;
    if (!view || !tf || !el) return; // (the refs are set: effects run after the JSX is mounted)
    const p = (ptz = new DigitalPTZ(view, tf, el, { persist_key: location.host }));
    onCleanup(() => p.destroy());
  });

  let fails = 0;
  createEffect(() => {
    attempt();
    setStats("");
    if (!loggedIn()) return setStatus(connError() && connError() + " - retrying...");
    if (!visible()) return setStatus("");
    if (!playing()) return setStatus("Paused");
    const s = stream();
    let gone = false, conn: Rtsp | undefined, n = 0, bytes = 0, t0 = performance.now(), last = t0, codec = "", w = 0;
    let heard = t0; // when the last sound packet came (starts at pipeline start, so no false "no sound" right after a reconnect)
    let timer: ReturnType<typeof setTimeout> | undefined, watch: ReturnType<typeof setInterval> | undefined;
    // tear this pipeline down and build a new one after the backoff
    const retry = (why: string) => {
      if (gone) return;
      stop();
      setStats("");
      setStatus(why + " - reconnecting...");
      timer = setTimeout(() => setAttempt((k) => k + 1), backoff(fails++));
    };
    const stop = () => { gone = true; clearInterval(watch); conn?.close(); sink.close(); };
    setStatus(attempt() ? "Reconnecting..." : "Connecting...");
    const useWebCodecs = !!window.VideoDecoder && !new URLSearchParams(location.search).has("mse"); // ?mse: test the MSE path
    let format = "";
    const makeSink = () => {
      const events: SinkEvents = {
        ok: () => {
          if (gone) return;
          fails = 0;
          setStatus("");
          if (canvas && canvas.width != w) { w = canvas.width; ptz?.recomputeRects(); } // the canvas got its picture size
        },
        fail: (m, transient) => (transient ? retry(m) : !gone && setStatus(m)),
        wantKey: () => {}, // RTSP has no "key frame now": the players wait for the next one (GOP: FrameInterval)
      };
      if (!canvas || !video) throw new Error("No picture element"); // cannot happen: effects run after the JSX is mounted
      return useWebCodecs ? webcodecsSink(canvas, events) : mseSink(video, events);
    };
    let sink = makeSink();
    setMode(useWebCodecs ? "canvas" : "video");
    const onFrame = (f: Frame) => {
      if (gone) return;
      last = performance.now();
      if (f.key) {
        const ps = paramSets(f), was = format;
        format = ps;
        if (was && ps != was) { // new format: the same player told so; a new one only if it cannot
          if (!sink.reformat(f)) { sink.close(); sink = makeSink(); }
          w = 0;
        }
      }
      sink.push(f);
      codec = f.codec.toUpperCase();
      n++; bytes += f.data.length;
      const dt = (last - t0) / 1000;
      if (dt > 1) {
        const mute = player() && last - heard > 3000 ? " - no sound from the camera" : "";
        setStats(`${codec} ${(n / dt).toFixed(1)} fps ${Math.round(bytes * 8 / dt / 1000)} kbit/s ${useWebCodecs ? "WebCodecs" : "MSE"} lag ${Math.round(sink.lag())} ms${mute}`);
        n = bytes = 0; t0 = last;
      }
    };
    // a stream that stopped without closing (camera or bridge hung, WiFi gone) or a picture stuck far behind
    watch = setInterval(() => {
      if (performance.now() - last > 3000) retry("No video");
      else if (sink.lag() > 5000) retry("Stalled");
    }, 1000);
    conn = new Rtsp(s);
    conn.onClose = (e) => retry(e.message);
    conn.open(wsBase() + "/rtsp").then<unknown>(() => !gone && conn?.play(onFrame, (d, law) => { if (gone) return; heard = performance.now(); player()?.push(d, law); })).catch((x: unknown) => retry(errText(x)));

    onCleanup(() => {
      clearTimeout(timer);
      if (!gone) stop();
    });
  });

  const save = () => {
    if (!canvas || !video) return;
    if (mode() == "video") { // copy the current video picture to the canvas first
      canvas.width = video.videoWidth; canvas.height = video.videoHeight;
      canvas.getContext("2d")?.drawImage(video, 0, 0);
    }
    canvas.toBlob((b) => {
      if (!b) return;
      const a = document.createElement("a");
      a.href = URL.createObjectURL(b);
      a.download = "snapshot-" + new Date().toISOString().slice(0, 19).replace(/:/g, "-") + ".jpg";
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    }, "image/jpeg", 0.9);
  };
  const pick = <T,>(setter: (v: T) => void, key: string) => (v: T) => { setter(v); localStorage[key] = v; };

  return (
    <div class="stage" ref={stage} classList={{ full: full() }}>
      <div class="view" ref={view}>
        <div class="tf" ref={tf}>
          <canvas ref={canvas} hidden={mode() != "canvas"} />
          <video ref={video} muted playsinline hidden={mode() != "video"} />
        </div>
        <Show when={status()}><span class="ph">{status()}</span></Show>
      </div>
      <div class="ov">{props.children}</div>
      <div class="bar">
        <button class="i" title={playing() ? "Pause" : "Play"} onClick={() => pick(setPlaying, "playing")(playing() ? 0 : 1)}>
          <Icon d={playing() ? "M7 5h4v14H7zM13 5h4v14h-4z" : "M8 5l11 7-11 7z"} />
        </button>
        <select value={stream()} onChange={(e) => pick(setStream, "stream")(e.currentTarget.value)}>
          <For each={STREAMS}>{([v, t]) => <option value={v}>{t}</option>}</For>
        </select>
        <span class="dim stats">{stats()}</span>
        <button class="i" title={player() ? "Sound off" : "Sound on"} onClick={toggleSound}>
          <Icon d={player() ? "M4 9h4l5-4v14l-5-4H4zM16 8.5a5 5 0 010 7M18.5 6a8.5 8.5 0 010 12" : "M4 9h4l5-4v14l-5-4H4zM16 9l5 6M21 9l-5 6"} stroke />
        </button>
        <button class="i" title="Save a JPEG" onClick={save}>
          <Icon d="M4 8h3l2-3h6l2 3h3v11H4zM12 10a3.5 3.5 0 100 7 3.5 3.5 0 000-7z" />
        </button>
        <button class="i" title="Full screen" onClick={toggleFull}>
          <Icon d={full() ? "M9 4v5H4M15 4v5h5M9 20v-5H4M15 20v-5h5" : "M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"} stroke />
        </button>
      </div>
    </div>
  );
}
