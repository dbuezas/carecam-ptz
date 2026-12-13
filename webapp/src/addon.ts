// Add-on settings through carecam_ws's /addon/NAME (no login; the page comes from the same server): GET returns the
// add-on's config file (key=value lines), PUT with key=value lines sets those keys and keeps the others. 404: the
// add-on is not installed. The file on the camera is the truth; the page only shows and changes it.
export type AddonConf = Record<string, string>;

// the add-ons whose settings a backup keeps (light-pins is the pins' live state, not a setting)
export const BACKUP_ADDONS = ["wifi-repeater", "lights-only-when-watched", "local-only"];

export class AddonError extends Error {
  constructor(message: string, readonly status: number) { super(message); }
}

export const confText = (c: AddonConf): string => Object.entries(c).map(([k, v]) => k + "=" + v).join("\n");

export async function addonReq(name: string, body?: string): Promise<AddonConf> {
  const r = await fetch(`/addon/${name}`, { method: body == null ? "GET" : "PUT", body });
  if (!r.ok) throw new AddonError(`HTTP ${r.status}`, r.status);
  // the last line of a key wins, as in the add-ons
  return Object.fromEntries((await r.text()).split("\n").filter((l) => l.includes("="))
    .map((l) => [l.slice(0, l.indexOf("=")), l.slice(l.indexOf("=") + 1)]));
}
