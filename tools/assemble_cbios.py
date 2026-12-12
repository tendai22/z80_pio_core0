# Minimal two-pass assembler for the instruction subset used in cbios.asm.
import re, ast, pathlib, struct
p=pathlib.Path(__file__).parent
lines=(p/'cbios.asm').read_text().splitlines(); sym={}
def val(s,passno):
 s=re.sub(r'\b([0-9][0-9A-F]*)H\b',lambda m:str(int(m[1],16)),s.strip())
 s=re.sub(r'\b[A-Z][A-Z0-9_]*\b',lambda m:str(sym[m[0]]) if m[0] in sym else ('0' if passno==1 else (_ for _ in ()).throw(ValueError(m[0]))),s)
 assert re.fullmatch(r'[0-9+\- ]+',s),s
 return sum(int(x) for x in re.findall(r'[+-]?\d+',s.replace(' ','')))
def enc(op,arg,pc,n):
 v=lambda s:val(s,n)
 b=lambda x:bytes([x&255]); w=lambda x:struct.pack('<H',x&65535)
 a=arg.split(','); r={'B':0,'C':1,'D':2,'E':3,'H':4,'L':5,'(HL)':6,'A':7}; rr={'BC':0,'DE':1,'HL':2,'SP':3}
 fixed={'DI':0xf3,'LDIR':0xedb0,'RET':0xc9,'RET Z':0xc8,'RET NC':0xd0,'XOR A':0xaf,'OR A':0xb7,'OR E':0xb3,'DEC B':0x05,'INC H':0x24,'INC D':0x14,'INC E':0x1c,'INC HL':0x23,'PUSH HL':0xe5,'POP HL':0xe1,'ADD HL,BC':0x09}
 k=(op+' '+arg).strip()
 if k in fixed:return bytes.fromhex(f'{fixed[k]:0{4 if fixed[k]>255 else 2}x}')
 if op=='LD':
  d,s=a
  if d in r and s in r:return b(0x40+8*r[d]+r[s])
  if d in rr:return b(1+16*rr[d])+w(v(s))
  if d.startswith('('):return b(0x22 if s=='HL' else 0x32)+w(v(d[1:-1]))
  if s.startswith('('):assert d=='A';return b(0x3a)+w(v(s[1:-1]))
  return b(6+8*r[d])+b(v(s))
 if op=='IN':return b(0xdb)+b(v(a[1][1:-1]))
 if op=='OUT':return b(0xd3)+b(v(a[0][1:-1]))
 if op in ('AND','CP','ADD'):return b({'AND':0xe6,'CP':0xfe,'ADD':0xc6}[op])+b(v(a[-1]))
 if op in ('JP','CALL'):return b(0xcd if op=='CALL' else 0xca if len(a)==2 else 0xc3)+w(v(a[-1]))
 if op=='JR':
  delta=v(a[-1])-pc-2
  if n==2:assert -128<=delta<=127
  return b({'NZ':0x20,'Z':0x28,'NC':0x30,'C':0x38}[a[0]] if len(a)==2 else 0x18)+b(delta)
 if op=='DW':return b''.join(w(v(x)) for x in a)
 if op=='DB':return b''.join(ast.literal_eval(x).encode('ascii') if x.startswith('"') else b(v(x)) for x in re.findall(r'"[^"]*"|[^,]+',arg))
 if op=='DS':return b(v(a[1]))*v(a[0])
 raise ValueError(k)
for n in (1,2):
 pc=0; out=bytearray(); listing=[]
 for i,line in enumerate(lines,1):
  s=line.split(';')[0].strip(); addr=pc; data=b''
  if s:
   if s.endswith(':'):sym[s[:-1]]=pc
   elif ' EQU ' in s:
    k,x=s.split(' EQU ');sym[k]=val(x,n)
   else:
    op,_,arg=s.partition(' ');arg=arg.strip()
    if op=='ORG':pc=val(arg,n);addr=pc
    elif op!='END':data=enc(op,arg,pc,n);pc+=len(data);out.extend(data)
  listing.append(f'{i:3} {addr:04X} {data[:12].hex(" ").upper():35} {line}')
  for j in range(12,len(data),12):listing.append(f'    {addr+j:04X} {data[j:j+12].hex(" ").upper()}')
assert len(out)==768
(p/'cbios.bin').write_bytes(out)
(p/'cbios.lst').write_text('\n'.join(listing)+'\n\nSYMBOLS\n'+'\n'.join(f'{k:12} {v:04X}' for k,v in sym.items())+'\n')
print(sym)
