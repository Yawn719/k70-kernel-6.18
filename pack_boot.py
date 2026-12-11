#!/usr/bin/env python3
import argparse, hashlib, pathlib, struct
p=argparse.ArgumentParser(); p.add_argument('--kernel',required=True); p.add_argument('--template',required=True); p.add_argument('--cmdline',required=True); p.add_argument('--output',required=True); a=p.parse_args()
h=bytearray(pathlib.Path(a.template).read_bytes()[:4096])
if h[:8]!=b'ANDROID!' or struct.unpack_from('<I',h,40)[0]!=4: raise SystemExit('need Android boot header v4 template')
c=a.cmdline.encode()
if len(c)>=512: raise SystemExit('cmdline too long')
h[44:556]=c+b'\0'*(512-len(c)); k=pathlib.Path(a.kernel).read_bytes(); struct.pack_into('<I',h,8,len(k)); out=h+k; out+=b'\0'*((-len(out))%4096); pathlib.Path(a.output).write_bytes(out); print(hashlib.sha256(out).hexdigest())
