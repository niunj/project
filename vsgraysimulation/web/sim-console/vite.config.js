import { fileURLToPath } from 'node:url';
import { defineConfig } from 'vite';

export default defineConfig({
  build: {
    rollupOptions: {
      input: {
        workspace: fileURLToPath(new URL('workspace.html', import.meta.url)),
        manager: fileURLToPath(new URL('manager.html', import.meta.url)),
        design: fileURLToPath(new URL('index.html', import.meta.url)),
        simulation: fileURLToPath(new URL('simulation.html', import.meta.url)),
        display: fileURLToPath(new URL('display.html', import.meta.url))
      }
    }
  }
});
