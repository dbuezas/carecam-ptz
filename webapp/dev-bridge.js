// The bridge for development, on this computer: the same two paths as carecam_ws on the camera, but to the
// camera over the LAN. `CAM=192.168.1.20 bun dev-bridge.js`, then open http://localhost:5173/?ws=localhost:8082
// (with `bun run dev`), or the built page: http://localhost:8082/
import net from "net";
const cam = process.env.CAM, port = +(process.env.PORT || 8082);
if (!cam) throw new Error("CAM=<camera ip> bun dev-bridge.js");
const TARGETS = { "/zj": 16668, "/rtsp": 8554, "/onvif": 6688 };
Bun.serve({
  port,
  fetch(req, srv) {
    const path = new URL(req.url).pathname;
    if (TARGETS[path] && srv.upgrade(req, { data: { path } })) return;
    if (path == "/") return new Response(Bun.file(import.meta.dir + "/dist/index.html"));
    return new Response("not found", { status: 404 });
  },
  websocket: {
    open(ws) {
      const s = (ws.data.s = net.connect(TARGETS[ws.data.path], cam));
      ws.data.q = [];
      s.on("connect", () => { for (const b of ws.data.q) s.write(b); ws.data.q = null; });
      s.on("data", (d) => ws.send(d));
      s.on("close", () => ws.close());
      s.on("error", () => ws.close());
    },
    message(ws, m) { const b = Buffer.from(m); ws.data.q ? ws.data.q.push(b) : ws.data.s.write(b); },
    close(ws) { ws.data.s.destroy(); },
  },
});
console.log(`dev bridge on :${port} -> ${cam}`);
