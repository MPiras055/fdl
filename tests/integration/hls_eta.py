"""HLS progress honesty: a stream whose master playlist declares three times its real bitrate (the
usual "peak" figure), served at a steady rate. The percentage must move steadily and the time
left must be close to the real time left from the first seconds on. (Before the size estimate
trusted the announced fragment lengths over the declared bitrate, the time left was 27 s too
long at the start and the bar sat at 87 % when the download ended.)

Usage: hls_eta.py PATH_TO_FDL_CLI
"""
import os, re, subprocess, sys, tempfile, time, shutil
HERE=os.path.join(os.path.dirname(os.path.abspath(__file__)),"..")
cli=sys.argv[1]
tmp=tempfile.mkdtemp(prefix="fdl-eta-")
src=os.path.join(tmp,"src"); os.mkdir(src)
MiB=1<<20
names=[]
for i in range(60):
    open(f"{src}/f{i}.ts","wb").write(os.urandom(MiB)); names.append(f"f{i}.ts")
open(f"{src}/media.m3u8","w").write("#EXTM3U\n#EXT-X-TARGETDURATION:4\n"+"".join(f"#EXTINF:4.0,\n{n}\n" for n in names)+"#EXT-X-ENDLIST\n")
# a master playlist declaring 3x the real bitrate (real: 1 MiB / 4 s = ~2.1 Mbit/s)
open(f"{src}/master.m3u8","w").write('#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=6300000\nmedia.m3u8\n')
sv=subprocess.Popen([sys.executable,"-I",HERE+"/support/server.py",src,"--rate",str(MiB)],stdout=subprocess.PIPE,text=True)
port=int(sv.stdout.readline())
env=dict(os.environ,XDG_CONFIG_HOME=tmp+"/cfg")
t0=time.time()
p=subprocess.Popen([cli,"-n","4","--fixed","-o",tmp+"/out.ts",f"http://127.0.0.1:{port}/master.m3u8"],stderr=subprocess.PIPE,env=env)
buf=b""; samples=[]
while True:
    ch=p.stderr.read1(256)
    if not ch: break
    buf+=ch
    for m in re.finditer(rb"\r\s*([\d.]+)%.*?eta (\d+|\?)",buf):
        pass
    parts=buf.split(b"\r"); buf=parts[-1]
    for l in parts[:-1]:
        m=re.search(rb"([\d.]+)%.*?eta (\d+)s",l)
        if m: samples.append((time.time()-t0,float(m.group(1)),int(m.group(2))))
end=time.time()-t0
sv.terminate()
print("total %.1fs"%end)
bad=[]
last=-9
for t,pct,eta in samples:
    if t-last>=2:
        print(f"t={t:5.1f}s  pct={pct:5.1f}  eta={eta:3d}s  actual left={end-t:5.1f}s  err={eta-(end-t):+5.1f}")
        last=t
        if t>=1.5 and abs(eta-(end-t))>5: bad.append(f"at {t:.1f}s the time left read {eta}s, really {end-t:.1f}s")
shutil.rmtree(tmp,ignore_errors=True)

pcts=[p for _,p,_ in samples]
if len(samples)<5: bad.append("too few progress samples")
if any(b<a-0.01 for a,b in zip(pcts,pcts[1:])): bad.append("the percentage went backwards")
if pcts and pcts[-1]<90: bad.append(f"the bar read only {pcts[-1]}% at the end")
if bad:
    print("FAIL:\n  "+"\n  ".join(bad)); sys.exit(1)
print("OK")
