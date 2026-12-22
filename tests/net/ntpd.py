# a tiny NTP server for the tests: always answers 2026-12-23 11:22:33 UTC + time since it started
import socket,struct,time
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(('127.0.0.1',123)); t0=time.time()
while 1:
    d,a=s.recvfrom(100); t=1798024953+2208988800+int(time.time()-t0)
    s.sendto(struct.pack('>BBBb11I',0x24,2,6,-20,0,0,0,t,0,t,0,t,0,t,0),a)
