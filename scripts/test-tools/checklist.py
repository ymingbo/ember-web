import asyncio, sys, pathlib, tempfile
sys.path.insert(0,'/app/working/workspaces/rjkf/projects/ember-web/ihw-server')
from aiohttp import ClientSession, web
import software as software_mod

async def main():
    from web_server import create_app
    with tempfile.TemporaryDirectory() as d:
        data = pathlib.Path(d)
        (data/'software').mkdir(parents=True)
        lib = software_mod.SoftwareLibrary(data)
        blob = b'\x00'*1024
        lib._save({'title':'跟我学Windows95','category':'学习','machine':'IBM PC',
                   'description':'裕兴通用 · 1.44 MB','size':len(blob),'published':1},
                  filename='win95.img', image=blob)
        runner = web.AppRunner(create_app(frozenset({'http://127.0.0.1'}), b'demo', b'demo', data_dir=data))
        await runner.setup()
        site = web.TCPSite(runner,'127.0.0.1',0); await site.start()
        url=f'http://127.0.0.1:{runner.addresses[0][1]}/'
        async with ClientSession() as s:
            ws = await s.ws_connect(url+'ws', protocols=['ihw-disk-v2'], origin='http://127.0.0.1')
            async def rd(tag,t=1.5):
                try: m=await asyncio.wait_for(ws.receive(),t)
                except asyncio.TimeoutError: print(f'{tag:18} <无响应>'); return None
                d=m.data if m.type==2 else m.data
                print(f'{tag:18} {d!r}'[:260]); return d
            await rd('greeting'); await ws.send_bytes(b'demo'); await rd('user')
            await ws.send_bytes(b'demo'); await rd('pass'); await ws.send_bytes(b'/p off'); await rd('p-off')
            await ws.send_bytes(b'L');   await rd('L')
            await ws.send_bytes(b'S?'); await rd('S? 分类表')
            await ws.send_bytes(b'ALL');await rd('ALL')
            await ws.send_bytes(b'LCL');await rd('LCL 文件列表')
            await ws.send_bytes(b'D I00000001.IMG'); await rd('D IMG',2.0)
            await ws.close()
        await runner.cleanup()
asyncio.run(main())
