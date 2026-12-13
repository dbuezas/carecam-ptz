import { createSignal, For, Show } from "solid-js";
import { device } from "./state";
import { Button, toast, type Json } from "./ui";
import { SECTIONS } from "./Settings";
import { addonReq, AddonError, BACKUP_ADDONS, confText, restoreConf, sameConf, type AddonConf } from "./addon";

// Export / import of the settings this page can change, as one JSON file. Each tab's values are read and written by
// the same load() and save() as the tab itself (Settings.tsx SECTIONS), so the file has the page's names ("Image":
// { ir, inv, ... }), not the camera's commands. The add-ons' settings are "addon:NAME" sections (their key=value
// lines). Import shows what differs and applies the sections picked. A tab's values the file does not have stay as they
// are; an add-on's keys the file does not have go back to the add-on's default, so the add-on ends up as the file says.
type Sections = Record<string, Json>;

async function readAll(): Promise<Sections> {
  const out: Sections = {};
  for (const s of SECTIONS) out[s.id] = await s.load(); // one at a time: the camera is small
  for (const n of BACKUP_ADDONS) {
    try { out["addon:" + n] = await addonReq(n); } catch (x) { if (!(x instanceof AddonError && x.status == 404)) throw x; }
  }
  return out;
}

const isObj = (v: unknown): v is Record<string, Json> => !!v && typeof v == "object" && !Array.isArray(v);
const same = (a: Json | undefined, b: Json | undefined): boolean => JSON.stringify(a) == JSON.stringify(b);
const errorText = (x: unknown): string => (x instanceof Error ? x.message : String(x));

const asConf = (v: Json | undefined): AddonConf => Object.fromEntries(Object.entries(isObj(v) ? v : {}).map(([k, x]) => [k, String(x)]));
// what a section becomes: a tab's values now with the file's on top; an add-on's file as the file says (addon.ts)
const merged = (name: string, now: Json | undefined, file: Json): Json =>
  name.startsWith("addon:") ? restoreConf(asConf(now), asConf(file)) : isObj(now) && isObj(file) ? { ...now, ...file } : file;
const sameSection = (name: string, a: Json | undefined, b: Json | undefined): boolean =>
  name.startsWith("addon:") ? sameConf(asConf(a), asConf(b)) : same(a, b);

async function write(name: string, want: Json, now: Json): Promise<void> {
  if (name.startsWith("addon:")) {
    const n = name.slice(6);
    await addonReq(n, confText(restoreConf(await addonReq(n), asConf(want))));
    return;
  }
  await SECTIONS.find((s) => s.id == name)!.save(want, now); // (`!`: only sections this page has get here)
}

interface Row { name: string; want: Json; now?: Json; missing: boolean; diff: boolean }
interface Import { model: string; rows: Row[]; pick: Record<string, boolean>; done: Record<string, string> }

export default function Backup() {
  // one state: the file being imported, with each section's comparison, the choices and the results
  const [imp, setImp] = createSignal<Import | null>(null);
  const model = (): string => device()?.Device?.DevModel ?? "";

  const exportAll = async () => {
    const sections = await readAll();
    const file = { format: "carecam-config/1", model: model(), firmware: device()?.Device?.DevVersion ?? "",
      exported: new Date().toISOString(), sections };
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([JSON.stringify(file, null, 1)], { type: "application/json" }));
    a.download = `config-${file.model || "carecam"}-${file.exported.slice(0, 10)}.json`;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    toast(`Exported ${Object.keys(sections).length} sections`);
  };

  const open = async (e: { currentTarget: HTMLInputElement }) => {
    const input = e.currentTarget, f = input.files?.[0];
    input.value = "";
    if (!f) return;
    let file: Json;
    try { file = JSON.parse(await f.text()) as Json; } catch { file = null; }
    if (!isObj(file) || file.format != "carecam-config/1" || !isObj(file.sections)) return toast("Not a CareCam configuration file");
    const now = await readAll();
    const rows = Object.entries(file.sections).map(([name, val]): Row => {
      const want = merged(name, now[name], val);
      return { name, want, now: now[name], missing: !(name in now), diff: !sameSection(name, want, now[name]) };
    });
    setImp({ model: String(file.model ?? ""), rows, pick: {}, done: {} });
  };
  // a section is chosen by the user's click, else by default: it differs and exists here
  const chosen = (r: Row): boolean => !r.missing && r.diff && (imp()?.pick[r.name] ?? true);
  const toggle = (r: Row) => setImp((s) => s && { ...s, pick: { ...s.pick, [r.name]: !chosen(r) } });
  const apply = async () => {
    for (const r of imp()?.rows.filter(chosen) ?? []) {
      const res = await write(r.name, r.want, r.now ?? null).then(() => "applied", (x: unknown) => "failed: " + errorText(x));
      setImp((s) => s && { ...s, done: { ...s.done, [r.name]: res } });
    }
    toast("Import done");
  };

  return (
    <>
      <h3>Configuration backup</h3>
      <p class="dim">Export saves the settings of these tabs, and the add-ons' settings, in one JSON file (it includes the
        Wi-Fi repeater's password: keep it private). Import shows what differs and applies the sections you pick.</p>
      <div class="btns">
        <Button class="g" onClick={exportAll}>Export</Button>
        <label class="btn g">Import...<input type="file" accept=".json,application/json" hidden onChange={(e) => open(e).catch((x: unknown) => toast(errorText(x)))} /></label>
      </div>
      <Show when={imp()}>
        {(s) => {
          const changed = () => s().rows.filter((r) => r.diff && !r.missing);
          return (
            <div class="imp">
              <Show when={s().model != model()}>
                <p class="err">This file is from a {s().model || "different camera"}; this camera is a {model()}.</p>
              </Show>
              <p class="dim">{changed().length} of {s().rows.length} sections differ from the camera
                {s().rows.some((r) => r.missing) ? "; sections this camera does not have are skipped" : ""}.</p>
              <div class="list">
                <For each={changed()}>
                  {(r) => (
                    <label class="row">
                      <input type="checkbox" checked={chosen(r)} onChange={() => toggle(r)} />
                      <span class="sp">{r.name}</span><small class="dim">{s().done[r.name]}</small>
                    </label>
                  )}
                </For>
              </div>
              <div class="btns">
                <Button onClick={apply}>Apply {s().rows.filter(chosen).length} sections</Button>
                <button class="g" onClick={() => setImp(null)}>Close</button>
              </div>
            </div>
          );
        }}
      </Show>
    </>
  );
}
