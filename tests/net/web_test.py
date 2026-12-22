# web_test.py [port]: the web page of a running x16metal (QEMU, see build.sh), checked from outside
import re,sys,os,subprocess,urllib.parse
B='http://127.0.0.1:%s'%(sys.argv[1] if len(sys.argv)>1 else '8080'); bad=0
def curl(*a):
    return subprocess.run(['curl','-s','-m','60',*a],capture_output=True).stdout
def ok(name,c):
    global bad; print('ok  ' if c else 'FAIL',name); bad+=not c
p=curl(B+'/').decode(); k=re.search(r'k value=(\w+)',p).group(1)
def do(a,d='',f='',n='',key=None):
    return curl(B+'/do','--data-urlencode','k='+(key or k),'--data-urlencode','a='+a,'--data-urlencode','d='+d,'--data-urlencode','f='+f,'--data-urlencode','n='+n).decode()
def msg(h):
    m=re.search(r'<div class=m>(.*?)</div>',h); return m.group(1) if m else ''
data=os.urandom(90001); open('/tmp/w1.bin','wb').write(data); open('/tmp/w2.bin','wb').write(b'corto\n')
ok('mkdir','data-f="Carpeta ñ &amp; más"' in do('mkdir',n='Carpeta ñ & más'))
D=urllib.parse.quote('Carpeta ñ & más')
h=curl('-F','u=@/tmp/w1.bin;filename=uno largo.bin','-F','u=@/tmp/w2.bin;filename=dós.txt',B+'/up?k='+k+'&d='+D).decode()
ok('upload: '+msg(h),'uno largo.bin' in h and '2' in msg(h))
ok('download',curl(B+'/get?k='+k+'&f='+D+'/uno%20largo.bin')==data)
ok('download utf-8 name',curl(B+'/get?k='+k+'&f='+D+'/d%C3%B3s.txt')==b'corto\n')
ok('upload again replaces',curl('-F','u=@/tmp/w2.bin;filename=uno largo.bin',B+'/up?k='+k+'&d='+D) and curl(B+'/get?k='+k+'&f='+D+'/uno%20largo.bin')==b'corto\n')
ok('rename','data-f="otro.bin"' in do('ren','Carpeta ñ & más','uno largo.bin','otro.bin'))
h=do('del','','Carpeta ñ & más'); ok('folder not empty: '+msg(h),'data-f="Carpeta' in h)
do('del','Carpeta ñ & más','otro.bin'); do('del','Carpeta ñ & más','dós.txt')
ok('delete','data-f="Carpeta' not in do('del','','Carpeta ñ & más'))
for f in ('kernel8.img','config.txt','x16'):
    h=do('del','',f); ok('protected: '+msg(h),'data-f="%s"'%f in h)
h=do('del','x16','X16DEMO.IMG'); ok('in use: '+msg(h),'data-f="X16DEMO.IMG"' in h)
h=do('del','','LICENCE.broadcom',key='0123'); ok('without the code: '+msg(h),'data-f="LICENCE.broadcom"' in h)
h=curl('-F','u=@/tmp/w2.bin;filename=malo.bin',B+'/up?k=0&d=').decode(); ok('upload without the code','malo.bin' not in h)
h=curl('-F','u=@/tmp/w2.bin;filename=../malo.bin',B+'/up?k='+k+'&d=').decode(); ok('path in the name goes away','data-f="malo.bin"' in h); do('del','','malo.bin')
h=curl(B+'/?k='+k+'&d=../x').decode(); ok('no ..','kernel8.img' in h)
ok('no passwords',b'404' in curl(B+'/get?k='+k+'&f=x16/x16.cfg'))
ok('reset: '+msg(do('reset')),True)
sys.exit(bad)
