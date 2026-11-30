import { useCallback, useEffect, useState } from 'react';

/**
 * 主题：暗色（默认）/ 亮色。
 *
 * 行为定死为两条，刻意不做第三档：
 *   1. 首次打开**一律暗色**，不看系统偏好 —— 这套界面是按深色设计的，
 *      亮色是给偏好明亮的人自己切的选项，不该被系统偏好替用户决定。
 *   2. 顶栏按钮在亮/暗之间**双向切换**，点了就记住，下次打开还是那个。
 *
 * 所以没有「跟随系统」这回事：不监听 prefers-color-scheme，
 * 也不需要区分「用户选过 / 没选过」。逻辑只有一条线：
 *   默认 dark → 用户点过之后，按 localStorage 里存的值走。
 *
 * 落地方式：把结果写到 <html data-theme="dark|light">，CSS 那边按这个选择器
 * 切变量（见 app.css 开头的变量块）。写 html 而不是 body，是因为 html 上的
 * 属性可以在 CSS 加载前就生效，避免刷新时闪一帧错误的底色。
 */

const STORAGE_KEY = 'ember-theme';

export type ThemeMode = 'dark' | 'light';

/** 默认主题。改这里就能换默认值，别处不用动。 */
const DEFAULT_THEME: ThemeMode = 'dark';

/** 读用户存过的选择；没存过（或存的值不合法）就用默认的暗色 */
function storedTheme(): ThemeMode {
  try {
    const v = localStorage.getItem(STORAGE_KEY);
    return v === 'dark' || v === 'light' ? v : DEFAULT_THEME;
  } catch {
    // 隐私模式 / 禁用存储：当作没存过
    return DEFAULT_THEME;
  }
}

/** 把主题写到 html 上，CSS 变量随之切换 */
function applyTheme(mode: ThemeMode) {
  document.documentElement.setAttribute('data-theme', mode);
  // 让浏览器的原生控件（滚动条、输入框光标）也跟着变
  document.documentElement.style.colorScheme = mode;
}

export function useTheme() {
  /* 初始值同步读，配合 index.html 里的预置脚本，连一帧闪屏都不会有 */
  const [theme, setThemeState] = useState<ThemeMode>(() => storedTheme());

  // 首次挂载就把属性写上（index.html 的内联脚本已经写过一次，这里兜底）
  useEffect(() => {
    applyTheme(theme);
  }, [theme]);

  /** 在亮/暗之间双向切换，并记住选择 */
  const toggleTheme = useCallback(() => {
    setThemeState((prev) => {
      const next: ThemeMode = prev === 'dark' ? 'light' : 'dark';
      applyTheme(next);
      try {
        localStorage.setItem(STORAGE_KEY, next);
      } catch {
        // 存不了就算了，本次会话内仍然生效
      }
      return next;
    });
  }, []);

  /** 显式指定主题（目前没接到界面，留作以后扩展用） */
  const setTheme = useCallback((next: ThemeMode) => {
    applyTheme(next);
    setThemeState(next);
    try {
      localStorage.setItem(STORAGE_KEY, next);
    } catch {
      /* 存不了就算了 */
    }
  }, []);

  return { theme, toggleTheme, setTheme, defaultTheme: DEFAULT_THEME };
}
