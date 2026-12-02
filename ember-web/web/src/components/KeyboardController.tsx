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

export function KeyboardController({
  port,
  onButtonDown,
  onButtonUp,
  enabled = true,
  learningMachineMode = false,
  onSendKey,
}: KeyboardControllerProps) {
  const keyMap = port === 1 ? KEY_MAP_PORT1 : KEY_MAP_PORT2;

  const handleKeyDown = useCallback(
    (e: KeyboardEvent) => {
      if (!enabled) return;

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
        const button = keyMap[e.code];
        onButtonDown(port, button);
      }
    },
    [enabled, keyMap, onButtonDown, port, learningMachineMode, onSendKey],
  );

  const handleKeyUp = useCallback(
    (e: KeyboardEvent) => {
      if (!enabled) return;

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
    [enabled, keyMap, onButtonUp, port, learningMachineMode, onSendKey],
  );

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
