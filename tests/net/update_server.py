# update_server.py <folder> <version> [port]: a stand-in for GitHub, for the QEMU build (which asks
# https://10.0.2.2:8443, see src/update/update.cpp). Serves <folder>/X16MetalCircle-<version>-sd.zip
# with a certificate made here; copy <folder>/ca.pem to the card as certs/cacert.pem.
import http.server,json,os,ssl,subprocess,sys
D,V=sys.argv[1:3]; P=int(sys.argv[3]) if len(sys.argv)>3 else 8443; R='/shaeon/X16MetalCircle/releases'; Z='X16MetalCircle-%s-sd.zip'%V
C,K=D+'/ca.pem',D+'/key.pem'
if not os.path.exists(C):
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','30','-subj','/CN=10.0.2.2','-addext','basicConstraints=critical,CA:TRUE','-keyout',K,'-out',C],check=True,capture_output=True)
if V=='cert': sys.exit()
class H(http.server.BaseHTTPRequestHandler):
    def go(s,code,body=b'',**h):
        s.send_response(code)
        for k,v in h.items(): s.send_header(k,v)
        s.send_header('Content-Length',str(len(body))); s.end_headers(); s.wfile.write(body)
    def do_GET(s):
        if s.path==R+'/latest': s.go(302,Location='https://10.0.2.2:%d%s/tag/v%s'%(P,R,V))
        elif s.path==R+'/download/v%s/%s'%(V,Z): s.go(302,Location='/files/'+Z)
        elif s.path=='/files/'+Z: s.go(200,open(D+'/'+Z,'rb').read())
        else: s.go(404,b'no')
    def log_message(s,f,*a): print('  github:',f%a,flush=True)
c=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(C,K)
h=http.server.ThreadingHTTPServer(('0.0.0.0',P),H); h.socket=c.wrap_socket(h.socket,server_side=True); h.serve_forever()
