import { defineConfig } from 'vite';
import react from '@vitejs/plugin-react';
import { readFileSync, statSync } from 'node:fs';
import { resolve } from 'node:path';

/**
 * 读出 public/wasm 下 wasm 与 data 的真实字节数，构建时注入前端。
 *
 * 前端加载前拿这两个数做一致性校验：和服务器上实际的文件大小比对，
 * 不一致就强制穿透缓存重取，仍不一致就明确报错。
 * 这样「.js 是新的、.data 是旧的」这种错配不会再变成
 * 「缺少 mapper 号 167 的插件」之类的怪现象。
 */
function wasmAssetSizes() {
  const dir = resolve(__dirname, 'public/wasm');
  const sizeOf = (name: string) => {
    try {
      return statSync(resolve(dir, name)).size;
    } catch {
      return 0;
    }
  };
  return {
    dataSize: sizeOf('ember_wasm.data'),
    wasmSize: sizeOf('ember_wasm.wasm'),
    /* 顺手取 data 包的内容哈希，作为缓存键的一部分：
       只要插件变了，URL 就变，浏览器不可能拿旧包。 */
    dataHash: (() => {
      try {
        const buf = readFileSync(resolve(dir, 'ember_wasm.data'));
        /* 简易 FNV-1a，够用且不依赖 node:crypto 的类型声明 */
        let h = 0x811c9dc5;
        for (let i = 0; i < buf.length; i++) {
          h ^= buf[i];
          h = Math.imul(h, 0x01000193) >>> 0;
        }
        return h.toString(36);
      } catch {
        return '0';
      }
    })(),
  };
}

// https://vitejs.dev/config/
export default defineConfig({
  plugins: [react()],
  /*
   * 构建号：注入到前端里，给 wasm/data 的 URL 加 ?v= 用。
   *
   * .wasm 和 .data 的文件名是固定的，静态服务器普遍长缓存；一旦浏览器缓存了旧
   * .data 而 .js 是新的，胶水代码里内嵌的插件偏移表就和实际内容错位，
   * 表现为「缺少 mapper 号 167 的插件」这类假报错，或插件内容张冠李戴。
   */
  define: {
    ...(() => {
      const s = wasmAssetSizes();
      return {
        __EMBER_BUILD__: JSON.stringify(String(Date.now())),
        __EMBER_DATA_SIZE__: JSON.stringify(s.dataSize),
        __EMBER_WASM_SIZE__: JSON.stringify(s.wasmSize),
        __EMBER_DATA_HASH__: JSON.stringify(s.dataHash),
      };
    })(),
  },
  /* 相对 base：包解压到任意子目录（http://host/xxx/）都能跑。
     默认的 '/' 会让 index.html 去 http://host/assets/... 找脚本，
     放子目录时全部 404，页面只剩一个空 #root —— 就是「一片白板」。 */
  base: './',
  server: {
    port: 5173,
    headers: {
      'Cross-Origin-Opener-Policy': 'same-origin',
      'Cross-Origin-Embedder-Policy': 'require-corp',
    },
  },
  build: {
    outDir: 'dist',
    sourcemap: true,
    rollupOptions: {
      output: {
        manualChunks: {
          'ember-wasm': ['./src/ember/ember_wasm.js'],
        },
      },
    },
  },
  optimizeDeps: {
    exclude: ['ember-wasm'],
  },
  assetsInclude: ['**/*.wasm', '**/*.data'],
});
