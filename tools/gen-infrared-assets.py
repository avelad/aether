#!/usr/bin/env python3
"""Embed the verbatim upstream universal libraries for first-use SD install."""
from pathlib import Path
import sys
source, destination = map(Path,sys.argv[1:])
lines=[]
for name in ('tv','audio','projector','ac'):
    data=(source/(name+'.ir')).read_bytes()
    lines.append('static const unsigned char IR_ASSET_'+name+'[] = {')
    lines.extend(','.join(str(x) for x in data[i:i+32])+',' for i in range(0,len(data),32))
    lines.append('};')
lines.append('static const struct { const char *name; const unsigned char *data; size_t size; } IR_ASSETS[] = {')
lines.extend('{"'+n+'",IR_ASSET_'+n+',sizeof(IR_ASSET_'+n+')},' for n in ('tv','audio','projector','ac'))
lines.append('};')
destination.write_text('\n'.join(lines)+'\n')
