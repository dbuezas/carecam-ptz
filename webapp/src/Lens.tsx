import { createSignal, For, Show } from "solid-js";
import { camNow, device, readConfig, setDevice, errText } from "./state";
import { toast } from "./ui";

// Lens buttons on the picture (cameras with a wide and a tele lens): W and T. The lens shown as chosen is the one in
// the camera's config (device()), read again after each switch, so it is the same truth the Image settings show.
// While a switch is on its way the pressed button is marked busy.
const LENSES: [id: number, label: string, title: string][] = [[0, "W", "Wide lens"], [1, "T", "Tele lens"]];

export function lensCount() {
  return +(device()?.Camera?.Sensor?.MaxLenCount || 1);
}
export const currentLens = () => +(device()?.Camera?.Sensor?.CurrentLenID ?? 0);

export async function setLens(id: number) {
  await camNow().call("3450", { LenID: String(id) });
  setDevice(await readConfig(camNow()));
}

export function LensButtons() {
  const [busy, setBusy] = createSignal<number | null>(null);
  const pick = async (id: number) => {
    if (busy() != null || id == currentLens()) return;
    setBusy(id);
    try { await setLens(id); } catch (x) { toast(errText(x), 1); }
    setBusy(null);
  };
  return (
    <Show when={lensCount() > 1}>
      <div class="lens">
        <For each={LENSES}>
          {([id, label, title]) => (
            <button title={title} classList={{ on: currentLens() == id, busy: busy() == id }} onClick={() => pick(id)}>{label}</button>
          )}
        </For>
      </div>
    </Show>
  );
}
