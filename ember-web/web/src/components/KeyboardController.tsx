import { useEffect, useCallback, useRef } from 'react';
import type { PadButton } from '../types/ember';

interface KeyboardControllerProps {
  port: 1 | 2;
  onButtonDown: (port: 1 | 2, button: PadButton) => void;
  onButtonUp: (port: 1 | 2, button: PadButton) => void;
  enabled?: boolean;
  /**
   * 学习机模式：将所有键盘事件直接转发给模拟器。
   * 为 true 时，同时也会处理手柄映射（FC 游戏在学习机上也能玩）。
   */
  learningMachineMode?: boolean;
  /** 学习机模式下的按键回调，参数为 KeyboardEvent.code 和是否按下 */
  onSendKey?: (code: string, down: boolean) => boolean;
  /**
   * 独占键盘：为 true 时，除了本页面自己的输入框，其余按键全部吞掉，
   * 不让浏览器拿去执行它自己的快捷键（Tab 切焦点、Ctrl+T 新标签、F5 刷新…）。
   * 由上层在「鼠标被捕获」时打开，见 EmulatorCanvas 的 pointerlockchange。
   */
  exclusive?: boolean;
}

/**
 * 键盘手柄映射：
 *   端口 1（玩家 1）：
 *     方向键 = 上下左右
 *     Z = A, X = B
 *     Shift = SELECT, Enter = START
 *
 *   端口 2（玩家 2）：
 *     WASD = 上下左右
 *     J = A, K = B
 *     U = SELECT, I = START
 *
 * v3：新增学习机模式——所有按键直接透传给模拟器键盘接口。
 * v4：新增独占键盘模式——解决模拟器与浏览器抢快捷键的问题。
 */
const KEY_MAP_PORT1: Record<string, PadButton> = {
  ArrowUp: 'UP',
  ArrowDown: 'DOWN',
  ArrowLeft: 'LEFT',
  ArrowRight: 'RIGHT',
  KeyZ: 'A',
  KeyX: 'B',
  ShiftLeft: 'SELECT',
  ShiftRight: 'SELECT',
  Enter: 'START',
};

const KEY_MAP_PORT2: Record<string, PadButton> = {
  KeyW: 'UP',
  KeyS: 'DOWN',
  KeyA: 'LEFT',
  KeyD: 'RIGHT',
  KeyJ: 'A',
  KeyK: 'B',
  KeyU: 'SELECT',
  KeyI: 'START',
};

/**
 * 这些键在独占模式下必须放行。
 *
 * 浏览器出于安全考虑不允许网页拦截它们（规范里规定这些组合是「不可取消」的），
 * 拦了也不生效，反而会让用户失去退出手段 —— 比如整个页面被卡住时，
 * Ctrl+W / Ctrl+T 是最后的出路。所以不要试图拦，让浏览器照常处理。
 */
function isBrowserReserved(e: KeyboardEvent): boolean {
  // F12 开发者工具、Ctrl+Shift+I/J/C 同理
  if (e.key === 'F12') return true;
  if (!(e.ctrlKey || e.metaKey)) return false;
  const key = e.key.toLowerCase();
  return ['w', 't', 'n', 'r', 'l', 'q', 'i', 'j', 'c'].includes(key);
}

/** 输入框、下拉框这类需要自己收键的元素，不能吞它们的按键。 */
function isTextEntryTarget(target: EventTarget | null): boolean {
  if (!(target instanceof HTMLElement)) return false;
  const tag = target.tagName;
  if (tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT') return true;
  return target.isContentEditable;
}

export function KeyboardController({
  port,
  onButtonDown,
  onButtonUp,
  enabled = true,
  learningMachineMode = false,
  onSendKey,
  exclusive = false,
}: KeyboardControllerProps) {
  const keyMap = port === 1 ? KEY_MAP_PORT1 : KEY_MAP_PORT2;

  const handleKeyDown = useCallback(
    (e: KeyboardEvent) => {
      if (!enabled) return;

      /* ---- 独占键盘：先决定这个键归谁 ----
         放在最前面，因为要抢在浏览器处理默认行为之前拦下来。
         注意：keydown 里 preventDefault 只对「可取消」的键有效，
         浏览器保留的组合（Ctrl+W 等）拦不住，见 isBrowserReserved 的说明。 */
      /* 输入框/文本域聚焦时按键归输入框：手柄映射里有 WASD 这类字母键，
         不排除的话在地址框打字会被 preventDefault 吃掉字母（实测踩坑）。 */
      if (isTextEntryTarget(e.target)) return;

      if (exclusive && !isBrowserReserved(e)) {
        e.preventDefault();
        e.stopPropagation();
      }

      // 学习机模式：所有按键直接透传
      if (learningMachineMode && onSendKey) {
        // 阻止常见的页面滚动等默认行为（方向键、空格等）
        const preventCodes = [
          'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight',
          'Space', 'Tab', 'Enter', 'Backspace',
        ];
        if (preventCodes.includes(e.code)) {
          e.preventDefault();
        }
        // 核心处理长按；浏览器的连发不应在复位或失焦清键后重新按下。
        if (e.repeat) return;
        onSendKey(e.code, true);
        // 同时也检查是否是手柄按键，保持兼容
        if (e.code in keyMap) {
          onButtonDown(port, keyMap[e.code]);
        }
        return;
      }

      // 普通 FC 模式：只处理手柄映射
      if (e.code in keyMap) {
        e.preventDefault();
        if (e.repeat) return;
        const button = keyMap[e.code];
        onButtonDown(port, button);
      }
    },
    [enabled, keyMap, onButtonDown, port, learningMachineMode, onSendKey, exclusive],
  );

  const handleKeyUp = useCallback(
    (e: KeyboardEvent) => {
      if (!enabled) return;

      /* 松开时也要拦。否则按住方向键拖页面的效果会在松开那一刻触发，
         更常见的是空格：按下被拦住、松开时浏览器仍会滚动页面。 */
      if (isTextEntryTarget(e.target)) return;

      if (exclusive && !isBrowserReserved(e)) {
        e.preventDefault();
        e.stopPropagation();
      }

      // 学习机模式：所有按键直接透传
      if (learningMachineMode && onSendKey) {
        const preventCodes = [
          'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight',
          'Space', 'Tab', 'Enter', 'Backspace',
        ];
        if (preventCodes.includes(e.code)) {
          e.preventDefault();
        }
        onSendKey(e.code, false);
        if (e.code in keyMap) {
          onButtonUp(port, keyMap[e.code]);
        }
        return;
      }

      // 普通 FC 模式
      if (e.code in keyMap) {
        e.preventDefault();
        const button = keyMap[e.code];
        onButtonUp(port, button);
      }
    },
    [enabled, keyMap, onButtonUp, port, learningMachineMode, onSendKey, exclusive],
  );

  /* 滚轮与右键菜单同理：捕获态下滚轮应该归模拟器（如果有映射），
     至少不能让它滚动整个页面。 */
  useEffect(() => {
    if (!exclusive) return;
    const stopWheel = (e: WheelEvent) => {
      if (isTextEntryTarget(e.target)) return;
      e.preventDefault();
    };
    /* 必须 passive: false，否则 preventDefault 无效。
       Chrome 默认把 window 上的 wheel 监听当作被动监听，不显式声明就拦不住。 */
    window.addEventListener('wheel', stopWheel, { passive: false });
    return () => window.removeEventListener('wheel', stopWheel);
  }, [exclusive]);

  /*
   * 监听器只挂一次，永不解绑。
   *
   * 原来写成 useEffect(..., [handleKeyDown, handleKeyUp])：这两个回调依赖 keyMap、
   * onButtonDown 等，父组件任何一次重渲染都可能换掉它们的身份，于是每次都会
   * 解绑再重绑。重绑之间存在空窗，而且 React 严格模式下 effect 会执行两次，
   * 一旦清理顺序错开，监听器就彻底没了 —— 表现是「键盘完全没反应」，
   * 但画面声音照常，手动在控制台加一个 keydown 监听反而一切正常。
   *
   * 改成用 ref 保存最新的回调，effect 依赖数组为空：监听器注册后常驻，
   * 回调永远是当前这一份。
   */
  const handlersRef = useRef({ handleKeyDown, handleKeyUp });
  handlersRef.current = { handleKeyDown, handleKeyUp };

  useEffect(() => {
    const onKeyDown = (e: KeyboardEvent) => handlersRef.current.handleKeyDown(e);
    const onKeyUp = (e: KeyboardEvent) => handlersRef.current.handleKeyUp(e);
    window.addEventListener('keydown', onKeyDown);
    window.addEventListener('keyup', onKeyUp);
    return () => {
      window.removeEventListener('keydown', onKeyDown);
      window.removeEventListener('keyup', onKeyUp);
    };
  }, []);

  return null; // 无 UI，只是事件监听
}
