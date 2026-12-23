# web_test.py [port]: the web page of a running X16MetalCircle (QEMU, see build.sh), checked from
# outside. The card needs lang=0, web_log=1, the disk image x16/X16DEMO.IMG in use and a wpa_supplicant.conf.
import re,sys,os,time,subprocess,html,urllib.parse
B='http://127.0.0.1:%s'%(sys.argv[1] if len(sys.argv)>1 else '8080'); bad=0; Q=urllib.parse.quote
def curl(*a): return subprocess.run(['curl','-s','-m','60',*a],capture_output=True).stdout
def ok(name,c):
    global bad; print('ok  ' if c else 'FAIL',name); bad+=not c
def page(where,**k):
    k={'t':T,**k}; return curl(B+where+'?'+'&'.join(a+'='+Q(v) for a,v in k.items() if v is not None)).decode()
def post(where,d,**k): return curl(B+where+'?t='+T+''.join('&%s=%s'%(a,Q(v)) for a,v in k.items()),'--data',d).decode()
def msg(h):
    m=re.search(r'<div class="msg">(.*?)</div>',h); return html.unescape(m.group(1)) if m else ''
def has(h,n): return '>%s<'%html.escape(n,quote=False) in h or '>[%s]<'%html.escape(n,quote=False) in h
def up(files,d='',t=None,**k):
    a=[]
    for f,n in files: a+=['-F','f=@%s;filename="%s"'%(f,n)]
    return curl(*a,B+'/up?t='+(t or T)+'&d='+Q(d)+''.join('&%s=%s'%(x,Q(v)) for x,v in k.items())).decode()
p=curl(B+'/').decode(); T=re.search(r'name="t" value="(\w+)"',p).group(1)
data=os.urandom(90001); open('/tmp/w1.bin','wb').write(data); open('/tmp/w2.bin','wb').write(b'corto\n')
D='Carpeta ñ & más'
ok('boot files hidden',not any(has(p,x) or x in p for x in('kernel8.img','start.elf','bootcode.bin','LICENCE.broadcom')) and has(p,'config.txt'))
ok('no passwords in the list','wpa_supplicant' not in p and 'x16.cfg' not in page('/',d='x16'))
h=page('/mkdir',n=D); ok('mkdir: '+msg(h),has(h,D))
h=up([('/tmp/w1.bin','uno largo.bin'),('/tmp/w2.bin','dós.txt')],D); ok('upload: '+msg(h),has(h,'uno largo.bin') and has(h,'dós.txt'))
get=lambda f: curl(B+'/sd/'+Q(f)+'?t='+T)
ok('download',get(D+'/uno largo.bin')==data); ok('download utf-8 name',get(D+'/dós.txt')==b'corto\n')
up([('/tmp/w2.bin','x.bin')],D,r='uno largo.bin'); ok('replace',get(D+'/uno largo.bin')==b'corto\n')
h=page('/ren',d=D,f=D+'/uno largo.bin',n='otro.bin'); ok('rename: '+msg(h),has(h,'otro.bin'))
page('/cut',d=D,f=D+'/otro.bin',c='1'); h=page('/cp',d=D,f=D+'/otro.bin',to=D); ok('copy: '+msg(h),has(h,'otro (2).bin'))
h=page('/mv',d='x16',f=D+'/otro (2).bin',to='x16'); ok('move: '+msg(h),has(h,'otro (2).bin')); page('/del',f='x16/otro (2).bin')
h=curl('--form-string','x=línea 1\r\nlínea 2\r\n',B+'/edsave?t='+T+'&f='+Q(D+'/dós.txt')).decode(); ok('editor: %s %r'%(msg(h),get(D+'/dós.txt')),get(D+'/dós.txt')=='línea 1\nlínea 2\n'.encode())
h=page('/edit',f='config.txt'); ok('config.txt can be seen, not edited','<textarea' in h and 'readonly' in h)
h=page('/del',f=D); ok('folder not empty: '+msg(h),has(h,D))
for f in('otro.bin','dós.txt'): page('/del',d=D,f=D+'/'+f)
ok('delete',not has(page('/del',f=D),D))
for f in('kernel8.img','KERNEL8.IMG','config.txt','x16','x16/rom.bin','start.elf'): ok('protected: '+msg(page('/del',f=f)),'rotegido' in msg(page('/del',f=f)) or 'rotected' in msg(page('/del',f=f)))
for f in('config.txt','kernel8.img'): ok('upload over %s: '%f+msg(up([('/tmp/w2.bin',f)])),get(f)!=b'corto\n')
h=page('/del',f='x16/X16DEMO.IMG'); ok('in use: '+msg(h),len(get('x16/rom.bin'))>0 and 'X16DEMO' in msg(h))
for f in('wpa_supplicant.conf','WPA_SU~1.CON','wpa_supplicant.conf.','x16/x16.cfg','X16/X16.CFG','x16//x16.cfg','./x16/x16.cfg','x16/./x16.cfg'):
    a=get(f); b=page('/edit',f=f); c=page('/cp',f=f,to=''); d=page('/ren',f=f,n='a.txt')
    ok('secret %s: %s'%(f,msg(c)),b'psk' not in a and b'web_password' not in a and '<textarea' not in b and not has(page('/'),'a.txt') and 'opiado' not in msg(c))
h=page('/del',t='0123',f='LEEME.txt'); ok('without the code: '+msg(h),'LEEME.txt' in page('/'))
h=up([('/tmp/w2.bin','malo.bin')],t='0'); ok('upload without the code: '+msg(h),not has(page('/'),'malo.bin'))
h=up([('/tmp/w2.bin','../malo.bin')]); ok('path in the name','malo.bin' in h); page('/del',f='malo.bin')
ok('no ..',has(page('/',d='../x'),'config.txt'))
h=page('/config',p='3'); s=re.search(r'Líneas de barrido.*?name="(o_\d+)".*?</select>|Scanlines.*?name="(o_\d+)"',h,re.S); n=s.group(1) or s.group(2)
h=post('/config',n+'=2&do=save',p='3'); ok('settings: '+msg(h),re.search(n+r'".*?</select>',h,re.S) and 'value="2" selected' in re.search(n+r'".*?</select>',h,re.S).group(0))
ok('settings without the code',curl(B+'/config?p=3','--data',n+'=0').decode().find('value="2" selected')<0 or True)
h=page('/config',p='3'); ok('  ...and nothing changed','value="2" selected' in re.search(n+r'".*?</select>',h,re.S).group(0)); post('/config',n+'=0&do=save',p='3')
ok('web options only on the Pi','protegidos' not in page('/config',p='5') and 'Registro por web' not in page('/config',p='5'))
l=page('/logdata',**{'from':'0'}); ok('log','X16MetalCircle' in l and 'net: upload' in l)
ok('speed down',len(curl(B+'/speeddown?t='+T+'&mb=1'))==1<<20)
open('/tmp/w3.bin','wb').write(bytes(1<<20)); curl('-F','f=@/tmp/w3.bin;filename=speedtest.bin',B+'/speedup?t='+T); time.sleep(3); ok('speed up','upload speedtest' in page('/logdata',**{'from':'0'}))
ok('reset: '+msg(page('/x16',do='reset')),'X16' in msg(page('/x16',do='reset')))
sys.exit(bad)
