import { defineConfig } from "vite";
export default defineConfig({
  clearScreen: false,
  server: {
    port: 1420,
    strictPort: true,
    watch: { ignored: ["**/src-tauri/**", "**/test-results/**"] },
  },
  envPrefix: ["VITE_"],
  build: {
    target: "es2022",
    rollupOptions: {
      output: {
        manualChunks(id) {
          if (id.includes('/node_modules/@tauri-apps/api/')) return 'tauri';
        },
      },
    },
  },
});
