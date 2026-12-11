/// <reference types="vite/client" />

/**
 * 构建期由 vite.config.ts 注入的常量。
 *
 * __EMBER_BUILD__      构建时间戳，给资源 URL 加 ?v=
 * __EMBER_DATA_SIZE__  public/wasm/ember_wasm.data 的真实字节数
 * __EMBER_WASM_SIZE__  public/wasm/ember_wasm.wasm 的真实字节数
 * __EMBER_DATA_HASH__  data 包的内容哈希，作为缓存键
 */
declare const __EMBER_BUILD__: string;
declare const __EMBER_DATA_SIZE__: number;
declare const __EMBER_WASM_SIZE__: number;
declare const __EMBER_DATA_HASH__: string;

declare const __EMBER_WASM_HASH__: string;
