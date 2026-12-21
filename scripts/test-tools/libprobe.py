import asyncio, sys, pathlib, tempfile
sys.path.insert(0,'/app/working/workspaces/rjkf/projects/ember-web/ihw-server')
from aiohttp import ClientSession
from zmodem import with_crc

async def main():
    from web_server import create_app
    with tempfile.TemporaryDirectory() as d:
        base = pathlib.Path(d)
        runner = __import__('aiohttp').web.AppRunner(
            create_app(frozenset({'http://127.0.0.1'}), b'demo', b'demo', data_dir=base))
        await runner.setup()
        site = __import__('aiohttp').web.TCPSite(runner, '127.0.0.1', 0)
        await site.start()
        url = f'http://127.0.0.1:{runner.addresses[0][1]}/'
        async with ClientSession() as s:
            # 不协商任何子协议，模拟原版客户端
            for protos in ([], ['ihw-disk-v2'], ['ihw-transfer-v1']):
                label = protos or '(无子协议)'
                ws = await s.ws_connect(url+'ws', protocols=protos, origin='http://127.0.0.1')
                print(f'\n===== 协商 {label} -> 实际 protocol={ws.protocol!r} =====')
                async def rd(tag, t=1.2):
                    try:
                        m = await asyncio.wait_for(ws.receive(), t)
                    except asyncio.TimeoutError:
                        print(f'  {tag:22} <无响应>'); return None
                    if m.type == 2:
                        print(f'  {tag:22} BIN {m.data!r}'[:200]); return m.data
                    if m.type == 1:
                        print(f'  {tag:22} TXT {m.data!r}'[:200]); return m.data
                    print(f'  {tag:22} type={m.type}'); return None
                await rd('greeting')
                await ws.send_bytes(b'demo'); await rd('username')
                await ws.send_bytes(b'demo'); await rd('password')
                await ws.send_bytes(b'/p off'); await rd('p-off')
                await ws.send_bytes(b'L');      await rd('L -> library prompt')
                await ws.send_bytes(b'S?');    await rd('S? -> categories')
                await ws.send_bytes(b'ALL');   await rd('ALL -> enter category')
                await ws.send_bytes(b'LCL');   await rd('LCL -> file list')
                await ws.send_bytes(b'D I0000001.IMG'); await rd('D I0000001.IMG', 3.0)
                await ws.send_bytes(b'D I0000001.IMG A'); await rd('D IMG A', 2.0)
                await ws.send_bytes(b'D I0000001.IMG\r'); await rd('D IMG CR', 2.0)
                await ws.close()
        await runner.cleanup()

asyncio.run(main())
