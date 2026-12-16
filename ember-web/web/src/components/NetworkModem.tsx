import { useEffect, useRef, type RefObject } from 'react';
import type { ModemSignals } from '../hooks/yuxingLocalModem';
import './NetworkModem.css';
import modemLogo from './yuxing-modem-logo.png';

type Props = {
  running: boolean;
  powered: boolean;
  onPower: () => void;
  endpoint: string;
  onEndpoint: (value: string) => void;
  status: string;
  onRecover?: () => void;
  signals: RefObject<ModemSignals | null>;
};

export function NetworkModem({ running, powered, onPower, endpoint, onEndpoint, status, signals, onRecover }: Props) {
  const face = useRef<HTMLDivElement>(null);
  const addressInput = useRef<HTMLInputElement>(null);
  useEffect(() => {
    if (!powered) return;
    let frame: number;
    function update(now: number) {
      const signal = signals.current;
      const panel = face.current;
      panel?.toggleAttribute('data-dial', !!signal?.dialing);
      panel?.toggleAttribute('data-carrier', !!signal?.carrier);
      panel?.toggleAttribute('data-tx', (signal?.txUntil ?? 0) > now);
      panel?.toggleAttribute('data-rx', (signal?.rxUntil ?? 0) > now);
      frame = requestAnimationFrame(update);
    }
    frame = requestAnimationFrame(update);
    return () => {
      cancelAnimationFrame(frame);
      for (const name of ['dial', 'carrier', 'tx', 'rx']) face.current?.removeAttribute(`data-${name}`);
    };
  }, [powered, signals]);

  const togglePower = () => {
    if (!powered && !endpoint.trim()) {
      addressInput.current?.focus();
      return;
    }
    onPower();
  };

  const powerLabel = powered ? '关闭调制解调器电源' : '打开调制解调器电源';
  return (
    <section className="panel network-panel" aria-labelledby="network-title">
      <h3 id="network-title" className="panel-title">网络</h3>
      <div className="modem-case">
        <div className="modem-brand">
          <img src={modemLogo} alt="" width="32" height="18" />
          <span>裕兴专用调制解调器</span>
        </div>
        <div className="modem-face" ref={face}>
          <div className="modem-lamps" aria-hidden="true">
            <span><i className={powered ? 'modem-power-light on' : 'modem-power-light'} />电源</span>
            <span><i className="modem-dial-light" />拨号</span>
            <span><i className="modem-carrier-light" />载波</span>
            <span><i className="modem-tx-light" />发送</span>
            <span><i className="modem-rx-light" />接收</span>
          </div>
          <button className="modem-switch" type="button" title={powerLabel} aria-label={powerLabel}
            aria-pressed={powered} disabled={!running && !powered} onClick={togglePower}>
            <span aria-hidden="true">I</span><span aria-hidden="true">O</span>
          </button>
        </div>
      </div>
      <div className="modem-status" role="status">{status || '调制解调器电源已关闭'}</div>
      {(() => {
        /* 复活站入口：由拨号地址推导同源首页（ws→http / wss→https），自建服务端也适用。
           地址无效或刚打开（未拨号）时不显示，避免给出打不开的链接。 */
        let site: URL | null = null;
        try {
          const u = new URL(endpoint);
          if (u.protocol === 'ws:' || u.protocol === 'wss:') {
            site = new URL('/', u);
            site.protocol = u.protocol === 'wss:' ? 'https:' : 'http:';
          }
        } catch { site = null; }
        if (!site) return null;
        return (
          <a className="modem-portal" href={site.href} target="_blank" rel="noreferrer"
            title="打开复活站首页：注册账号、查看公告、网页版邮箱与论坛">
            ◈ 裕兴瀛海威时空复活站
          </a>
        );
      })()}
      {onRecover && <button className="btn btn-compact" type="button" onClick={onRecover}>复位并退出等待</button>}
      <label className="modem-label" htmlFor="ihw-endpoint">请输入裕兴瀛海威时空复活站的 WebSocket 地址</label>
      <input ref={addressInput} className="modem-endpoint" id="ihw-endpoint" type="url" value={endpoint}
        onChange={event => onEndpoint(event.target.value)} disabled={powered}
        spellCheck={false} />
    </section>
  );
}
