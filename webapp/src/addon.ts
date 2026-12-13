// Add-on settings through carecam_ws's /addon/NAME (no login; the page comes from the same server): GET returns the
// add-on's config file (key=value lines), PUT with key=value lines sets those keys and keeps the others (an empty
// value means the add-on's default). 404: the add-on is not installed. The file on the camera is the truth; the page only shows and changes it.
export type AddonConf = Record<string, string>;

// the add-ons whose settings a backup keeps (light-pins is the pins' live state, not a setting)
export const BACKUP_ADDONS = ["wifi-repeater", "lights-only-when-watched", "local-only"];

export class AddonError extends Error {
  constructor(message: string, readonly status: number) { super(message); }
}

// A backup's add-on section written over what the camera has: the file's keys, and every other key the camera has
// set to empty (the add-on's default), so the camera ends up as the file says. An empty value and a missing key mean
// the same, so they compare equal.
export const restoreConf = (now: AddonConf, file: AddonConf): AddonConf => ({
  ...Object.fromEntries(Object.keys(now).map((k) => [k, ""])), ...file });
const set = (c: AddonConf): string => JSON.stringify(Object.entries(c).filter(([, v]) => v !== "").sort());
export const sameConf = (a: AddonConf, b: AddonConf): boolean => set(a) == set(b);

export const confText = (c: AddonConf): string => Object.entries(c).map(([k, v]) => k + "=" + v).join("\n");

export async function addonReq(name: string, body?: string): Promise<AddonConf> {
  const r = await fetch(`/addon/${name}`, { method: body == null ? "GET" : "PUT", body });
  if (!r.ok) throw new AddonError(`HTTP ${r.status}`, r.status);
  // the last line of a key wins, as in the add-ons
  return Object.fromEntries((await r.text()).split("\n").filter((l) => l.includes("="))
    .map((l) => [l.slice(0, l.indexOf("=")), l.slice(l.indexOf("=") + 1)]));
}
