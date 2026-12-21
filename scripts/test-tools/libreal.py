"""Drive the original client through the file library and capture the bytes."""
import asyncio, sys, pathlib, tempfile, shutil, base64, functools, http.server, threading, subprocess
from playwright.async_api import async_playwright

ROOT = pathlib.Path('/app/working/workspaces/rjkf/projects/ember-web/ember-web')
SERVICE = ROOT.parent / 'ihw-server'

async def main():
    from aiohttp import web, ClientSession
    sys.path.insert(0, str(SERVICE))
    import software as software_mod

    with tempfile.TemporaryDirectory() as directory:
        base = pathlib.Path(directory) / 'app'
        shutil.copytree(ROOT / 'web/dist', base)
        shutil.copyfile('/app/working/media/vocechat/294ed1bf89c5.img', base / 'YuXing.img')
        js = next((base / 'assets').glob('ember-wasm-*.js')).name
        script = ("const fs=require('fs'),ts=require('./node_modules/typescript');"
                  "console.log(ts.transpileModule(fs.readFileSync('src/hooks/yuxingLocalModem.ts','utf8'),"
                  "{compilerOptions:{target:ts.ScriptTarget.ES2022,module:ts.ModuleKind.ESNext}}).outputText)")
        (base / 'modem.js').write_bytes(subprocess.check_output(['node', '-e', script], cwd=ROOT / 'web'))

        # Seed a real software library so LCL returns I0000001.IMG
        data_dir = pathlib.Path(directory) / 'data'
        (data_dir / 'software').mkdir(parents=True)
        lib = software_mod.SoftwareLibrary(data_dir)
        blob = b'\x00' * 1024
        try:
            lib._save({'title': '跟我学Windows95', 'category': '学习', 'machine': 'IBM PC',
                       'description': '裕兴通用 · 1.44 MB', 'size': len(blob),
                       'published': 1}, filename='win95.img', image=blob)
            print('SEEDED library items:', [(i['id'], i['title']) for i in lib.items()], flush=True)
        except Exception as e:
            print('SEED FAILED:', e, flush=True)

        class Handler(http.server.SimpleHTTPRequestHandler):
            def log_message(self, *a): pass
        with http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Handler, directory=directory)) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            url = f'http://127.0.0.1:{server.server_port}/app/'
            from web_server import create_app
            import server as srvmod
            import web_server as wsmod
            _orig_respond = srvmod.Session.respond
            def _patched(self, data):
                try:
                    line = data.strip().upper()
                except Exception:
                    line = b''
                print(f'CMD>> {line!r}', flush=True)
                if line == b'LS YUXING2':
                    print('EXPERIMENT: LS YUXING2 -> SILENT (观察客户端下一步)', flush=True)
                    return b''
                if line == b'LLCL':
                    rows = [
                        b'I00000002.IMG'.ljust(16) + b'1.44M'.ljust(11) + '裕兴电子表'.encode('gb2312'),
                        b'I00000001.IMG'.ljust(16) + b'1.44M'.ljust(11) + '跟我学Windows95'.encode('gb2312'),
                    ]
                    payload = b'=\r\n' + b'\r\n'.join(rows) + b'\r\n\r\n' + srvmod.END
                    print('EXPERIMENT: LLCL -> 3-col IMG list', flush=True)
                    return payload
                return _orig_respond(self, data)
            srvmod.Session.respond = _patched
            wsmod.Session = srvmod.Session
            import server as srvmod
            import web_server as wsmod
            import server as srvmod
            import web_server as wsmod
            runner = web.AppRunner(create_app(frozenset({url.removesuffix('/app/')}), b'demo', b'demo', data_dir=data_dir))
            await runner.setup()
            site = web.TCPSite(runner, '127.0.0.1', 0)
            await site.start()
            service_url = f'http://127.0.0.1:{runner.addresses[0][1]}/'
            try:
                async with async_playwright() as pw:
                    browser = await pw.chromium.launch(executable_path='/usr/bin/chromium', headless=True,
                                                       args=['--no-sandbox'])
                    context = await browser.new_context()
                    endpoint = service_url.replace('http:', 'ws:') + 'ws'
                    page = await context.new_page()
                    page.on('pageerror', lambda e: print('pageerror:', e, flush=True))
                    await page.goto(url + 'probe.html')
                    await page.evaluate('''async ({js, endpoint})=>{
                      const {default:create}=await import('./assets/'+js);
                      const {YuxingLocalModem}=await import('./modem.js');
                      const M=await create({locateFile:p=>new URL('wasm/'+p,document.baseURI).href});
                      const E=new M.EmberWasm();
                      async function load(name,fn){const b=new Uint8Array(await(await fetch(name)).arrayBuffer());
                        const p=E.allocBuffer(b.length);M.HEAPU8.set(b,p);const r=fn(p,b.length);E.freeBuffer(p);
                        if(r)throw Error(E.getError());}
                      await load('roms/yuxing_v9.2-f.rom',(p,n)=>E.loadRomAsMachine(p,n,'yuxingf'));
                      E.powerOn();
                      await load('YuXing.img',(p,n)=>E.floppyInsert(0,p,n,false,'YuXing.img'));
                      window.E=E;window.M=M;window.events=[];window.tx=[];window.incoming=0;
                      const take=E.modemTakeSent.bind(E);
                      E.modemTakeSent=()=>{const v=take();if(v>=0)tx.push(v);return v;};
                      const rx=E.modemReceive.bind(E);
                      E.modemReceive=v=>{if(rx(v)){incoming++;return true;}return false;};
                      window.step=(n)=>{for(let i=0;i<n;i++){E.runFrame();window.modem?.pump();}};
                      window.tap=k=>{E.sendKey(k,true);step(8);E.sendKey(k,false);step(16);};
                      window.attach=()=>{window.modem=new YuxingLocalModem(E,t=>events.push(t),new URL(endpoint));};
                      window.image=()=>{const c=document.createElement('canvas');
                        const w=E.getFrameWidth(),h=E.getFrameHeight(),p=E.getFramebufferPtr();
                        c.width=w;c.height=h;
                        c.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(M.HEAPU8.slice(p,p+4*w*h)),w,h),0,0);
                        return c.toDataURL().split(',')[1];};
                      window.readGuest=()=>{E.modemEnable(false);const p=E.saveState(),n=E.lastStateSize,b=M.HEAPU8.slice(p,p+n);E.freeState(p);E.modemEnable(true);const r=b.findIndex((x,i)=>x==82&&b[i+1]==65&&b[i+2]==77&&b[i+3]==95&&b[i+4]==0&&b[i+5]==8)+8;const t=b.length-25;return {x:b[r+0x203],y:b[r+0x200],mouse:b[r+0xc1],serial:b[r+0xec],flags:b[r+0xf4],paddr:b[r+0x12],pc:(b[t+4]|b[t+5]<<8).toString(16)};};
                      window.clickAt=(x,y)=>{const old=readGuest();let pos=old;for(let i=0;i<18;i++){const dx=x-pos.x,dy=y-pos.y;if(Math.abs(dx)<4&&Math.abs(dy)<4)break;E.sendMouse(0,-1,-1,Math.max(-16,Math.min(16,dx)),Math.max(-16,Math.min(16,dy)),0,0);step(14);pos=readGuest();}const reached=readGuest();E.sendMouse(1,-1,-1,0,0,1,0);step(16);E.sendMouse(2,-1,-1,0,0,0,0);step(20);return {old,reached};};
                      step(500);tap('Enter');step(100);tap('F10');step(550);tap('Enter');step(100);attach();
                    }''', {'js': js, 'endpoint': endpoint})

                    async def step(n):
                        for i in range(0, n, 15):
                            await page.evaluate('(n)=>step(n)', min(15, n - i)); await asyncio.sleep(.01)

                    async def shot(name):
                        p = pathlib.Path(f'/tmp/lib-{name}.png')
                        p.write_bytes(base64.b64decode(await page.evaluate('image()')))
                        print(p, flush=True); return str(p)

                    def _wire(dirn, f):
                        print(f'W{dirn} {f!r}', flush=True)
                    page.on('websocket', lambda w: (
                        w.on('framesent', lambda f: _wire('OUT', f)),
                        w.on('framereceived', lambda f: _wire('IN', f))))

                    # dial + login
                    await page.evaluate("tap('KeyD')"); await step(350)
                    for stage in ['username','password']:
                        await page.evaluate("for(const k of ['KeyD','KeyE','KeyM','KeyO','Enter'])tap(k)"); await step(130)
                    await step(200)
                    print('logged in', flush=True)
                    await shot('after-login')

                    # 裕兴世界 -> 软件下载 (图标 x=176..222 中心 199, y=115)
                    await page.evaluate('([x,y])=>clickAt(x,y)', [52,70]); await step(350)
                    print('=== 裕兴世界 ===', flush=True); await shot('world')
                    print('=== 点 软件下载 ===', flush=True)
                    await page.evaluate("tx.length=0")
                    r=await page.evaluate('([x,y])=>clickAt(x,y)', [199,115])
                    print('  reached', r['reached'], flush=True)
                    for i in range(30):
                        await step(20); await shot(f'sw{i}')
                    # 手动敲命令: 先关掉当前文档窗口
                    for _ in range(2):
                        await page.evaluate("tap('Escape')"); await step(150)
                    # 遍历裕兴世界 6 个子项, 记录每个发出的命令
                    for (x,y,label) in [(40,62,'gonggao'),(100,62,'liuyan'),(160,62,'diannao'),
                                        (40,115,'tushuguan'),(100,115,'chaoshi'),(199,115,'ruanjian')]:
                        await page.evaluate('([x,y])=>clickAt(x,y)', [52,70]); await step(300)
                        await page.evaluate("tx.length=0")
                        await page.evaluate('([x,y])=>clickAt(x,y)', [x,y]); await step(500)
                        tx=bytes(await page.evaluate('tx'))
                        print(f'  裕兴世界 {label} ({x},{y}) -> tx={tx[:100]!r}', flush=True)
                        await shot(f'sub-{label}')
                        for _ in range(2):
                            await page.evaluate("tap('Escape')"); await step(120)
            finally:
                await runner.cleanup()
                server.shutdown()

asyncio.run(main())
