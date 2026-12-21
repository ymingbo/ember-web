"""诊断：确认 D 与 Z 各自走了哪个分支。"""
import asyncio, sys, pathlib, tempfile, shutil, base64, functools, http.server, threading, subprocess, traceback
from playwright.async_api import async_playwright

ROOT = pathlib.Path('/app/working/workspaces/rjkf/projects/ember-web/ember-web')
SERVICE = ROOT.parent / 'ihw-server'


async def main():
    from aiohttp import web, WSMsgType
    sys.path.insert(0, str(SERVICE))
    import software as software_mod

    with tempfile.TemporaryDirectory() as directory:
        base = pathlib.Path(directory) / 'app'
        shutil.copytree(ROOT / 'web/dist', base)
        shutil.copyfile(ROOT / 'web/probe.html', base / 'probe.html')
        shutil.copyfile('/tmp/blank-formatted.img', base / 'blank.img')
        shutil.copyfile('/app/working/media/vocechat/294ed1bf89c5.img', base / 'YuXing.img')
        js = next((base / 'assets').glob('ember-wasm-*.js')).name
        script = ("const fs=require('fs'),ts=require('./node_modules/typescript');"
                  "console.log(ts.transpileModule(fs.readFileSync('src/hooks/yuxingLocalModem.ts','utf8'),"
                  "{compilerOptions:{target:ts.ScriptTarget.ES2022,module:ts.ModuleKind.ESNext}}).outputText)")
        (base / 'modem.js').write_bytes(subprocess.check_output(['node', '-e', script], cwd=ROOT / 'web'))

        data_dir = pathlib.Path(directory) / 'data'
        (data_dir / 'software').mkdir(parents=True)
        lib = software_mod.SoftwareLibrary(data_dir)
        image=target=(ROOT/'web/public/floppies/yuxing'/sys.argv[1]).read_bytes()
        (base/'blank.img').write_bytes(bytes(1474560))
        lib._save({'title': ('裕兴电子表' if 'spreadsheet' in sys.argv[1] else '跟我学Windows95'), 'category': '学习', 'machine': 'IBM PC',
                   'description': '裕兴通用', 'size': len(image), 'published': 1},
                  filename='win95.img', image=bytes(image))
        print('SEEDED:', [(i['id'], i['title']) for i in lib.items()], flush=True)

        class Handler(http.server.SimpleHTTPRequestHandler):
            def log_message(self, *a): pass

        with http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Handler, directory=directory)) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            url = f'http://127.0.0.1:{server.server_port}/app/'

            from web_server import create_app
            import server as srvmod
            import web_server as wsmod
            import zmodem as zmodem_mod

            _orig = srvmod.Session.respond

            def _rec(self, data):
                line = data.strip().upper()
                r = _orig(self, data)
                print(f'      >>> respond({line!r}) -> {len(r)}B lib={self.library_open}', flush=True)
                return r

            srvmod.Session.respond = _rec
            wsmod.Session = srvmod.Session

            orig=zmodem_mod.Download.receive
            def observe(self,byte):
                try:r=orig(self,byte)
                except Exception as err:print('ERROR',repr(err),self.sent,flush=True);raise
                if r and (self.phase!='block_ack' or self.sent%32768==0):print(self.phase,self.sent,len(r),flush=True)
                return r
            zmodem_mod.Download.receive=observe
            runner = web.AppRunner(create_app(frozenset({url.removesuffix('/app/')}), b'demo', b'demo', data_dir=data_dir))
            await runner.setup()
            site = web.TCPSite(runner, '127.0.0.1', 0)
            await site.start()
            service_url = f'http://127.0.0.1:{runner.addresses[0][1]}/'
            try:
                async with async_playwright() as pw:
                    browser = await pw.chromium.launch(executable_path='/usr/bin/chromium', headless=True, args=['--no-sandbox'])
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
                      window.attach=()=>{window.modem=new YuxingLocalModem(E,t=>events.push(t),new URL(endpoint),undefined,undefined,first=>{const p=E.floppyGetImage(0);const a=M.HEAPU8.slice(p,p+E.lastImageSize);return first&&a.some(x=>x)?null:a});};
                      window.image=()=>{const c=document.createElement('canvas');
                        const w=E.getFrameWidth(),h=E.getFrameHeight(),p=E.getFramebufferPtr();
                        c.width=w;c.height=h;
                        c.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(M.HEAPU8.slice(p,p+4*w*h)),w,h),0,0);
                        return c.toDataURL().split(',')[1];};
                      window.readGuest=()=>{E.modemEnable(false);const p=E.saveState(),n=E.lastStateSize,b=M.HEAPU8.slice(p,p+n);E.freeState(p);E.modemEnable(true);const r=b.findIndex((x,i)=>x==82&&b[i+1]==65&&b[i+2]==77&&b[i+3]==95&&b[i+4]==0&&b[i+5]==8)+8;const t=b.length-25;return {regs:Array.from(b.slice(r+64,r+96)),x:b[r+0x203],y:b[r+0x200],mouse:b[r+0xc1],serial:b[r+0xec],flags:b[r+0xf4],paddr:b[r+0x12],pc:(b[t+4]|b[t+5]<<8).toString(16)};};
                      window.clickAt=(x,y)=>{let pos=readGuest();
                        for(let i=0;i<30;i++){const dx=x-pos.x,dy=y-pos.y;
                          if(Math.abs(dx)<=2&&Math.abs(dy)<=2)break;
                          E.sendMouse(0,-1,-1,Math.max(-12,Math.min(12,dx)),Math.max(-12,Math.min(12,dy)),0,0);
                          step(16);pos=readGuest();}
                        const reached=readGuest();
                        E.sendMouse(1,x,y,0,0,1,0);step(20);
                        E.sendMouse(2,x,y,0,0,0,0);step(24);
                        return {reached};};
                      step(500);tap('Enter');step(100);tap('F10');step(550);tap('Enter');step(100);attach();
                    }''', {'js': js, 'endpoint': endpoint})

                    async def step(n):
                        for i in range(0, n, 15):
                            await page.evaluate('(n)=>step(n)', min(15, n - i))
                            await asyncio.sleep(.01)

                    await page.evaluate("tap('KeyD')"); await step(350)
                    for stage in ['username', 'password']:
                        await page.evaluate("for(const k of ['KeyD','KeyE','KeyM','KeyO','Enter'])tap(k)"); await step(150)
                    await step(250)
                    print('=== 换盘：A 驱 拔出系统盘 -> 插入已格式化空白盘 ===', flush=True)
                    print('  eject A =', await page.evaluate('E.floppyEject(0)'), flush=True)
                    await step(120)
                    print('  A inserted?', await page.evaluate('E.floppyInserted(0)'), flush=True)
                    print('  insert blank =', await page.evaluate('''async ()=>{
                      const b=new Uint8Array(await(await fetch('blank.img')).arrayBuffer());
                      const p=E.allocBuffer(b.length);M.HEAPU8.set(b,p);
                      const r=E.floppyInsert(0,p,b.length,false,'blank.img');
                      E.freeBuffer(p); return r; }'''), flush=True)
                    await step(300)
                    print('  A inserted now?', await page.evaluate('E.floppyInserted(0)'), flush=True)
                    await page.evaluate('([x,y])=>clickAt(x,y)', [55, 79]); await step(450)
                    await page.evaluate('([x,y])=>clickAt(x,y)', [199, 159]); await step(700)
                    print('=== 进文件库 ===', flush=True)
                    await page.evaluate("tap('KeyD')")
                    for i in range(6000):
                        snap=await page.evaluate("()=>{step(32);return [events.at(-1),tx.length,incoming,E.floppyWrites(0),modem.settling,modem.repeat,modem.queue.length,modem.connected]}")
                        if i%50==0:print(i,snap,flush=True)
                        if not snap[-1] or 'SHA-256' in snap[0]:break
                        if i>12 and snap==prev and stale>180:break
                        stale=stale+1 if i and prev==snap else 0
                        prev=snap
                        await asyncio.sleep(.002)
                    await step(180)
                    print(await page.evaluate("readGuest()"))
                    print('end',snap,bytes(await page.evaluate('tx.slice(-55)')),flush=True)
                    raw=await page.evaluate("""async()=>{const p=E.floppyGetImage(0),n=E.lastImageSize;const b=M.HEAPU8.slice(p,p+n);return await new Promise(resolve=>{let f=new FileReader();f.onload=()=>resolve(f.result.split(',')[1]);f.readAsDataURL(new Blob([b]))})}""")
                    disk=base64.b64decode(raw);blank=pathlib.Path('/tmp/blank-formatted.img').read_bytes();assert len(disk)==len(blank)==1474560
                    print('DIFF',[(i,disk[i*512:i*512+8].hex()) for i in range(2880) if disk[i*512:i*512+512]!=target[i*512:i*512+512]][:25])
                    expected=bytearray(blank);expected[40*512:42*512]=image[512:1536];expected[70*512:71*512]=image[1536:2048];print('MATCH',disk==target,await page.evaluate('events.slice(-3)'))
                    pathlib.Path(f'/tmp/yx-{sys.argv[1]}.png').write_bytes(base64.b64decode(await page.evaluate('image()')))
            finally:
                await runner.cleanup()
                server.shutdown()

asyncio.run(main())
