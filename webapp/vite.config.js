import { defineConfig } from "vite";
import solid from "vite-plugin-solid";
import { viteSingleFile } from "vite-plugin-singlefile";

// One self-contained, minified index.html (JS and CSS inlined): carecam_ws serves it on the camera.
export default defineConfig({
  plugins: [solid(), viteSingleFile()],
  build: { target: "es2020", minify: "terser", terserOptions: { compress: { passes: 2 } }, cssMinify: true, modulePreload: false },
});
