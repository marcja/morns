"""Scan the norns-community catalog clones (tools/survey/README.md) into scan.json.

usage: python3 -I tools/survey/scan.py <repos dir>

scan.json is written next to this script. Per repo, besides engines and flags:
  norns_calls   sorted names after `_norns.` in the scripts' Lua (e.g. "poll_start", "grid.key")
  core_modules  sorted lua/core modules the scripts require (e.g. "core/clock")
Patterns are regex heuristics over comment-stripped Lua.
"""
import os,re,sys,json,collections
HERE=os.path.dirname(os.path.abspath(__file__))
NORNS_CALL=re.compile(r'(?<![\w.])_norns\.(\w+(?:\.\w+)*)')
CORE_REQ=re.compile(r'(?<![\w.])require\s*\(?\s*"\x00(\d+)"')
LONG_OPEN=re.compile(r'\[(=*)\[')

def lua_code(t):
  """(code, strings): t with comments removed and every string literal replaced by "\\x00<i>" (strings[i] is its text)."""
  out=[]; strs=[]; i=0; n=len(t)
  while i<n:
    c=t[i]
    if c=='-' and t.startswith('--',i):
      m=LONG_OPEN.match(t,i+2)
      if m:
        e=t.find(']'+m.group(1)+']',m.end())
        i=n if e<0 else e+len(m.group(1))+2
      else:
        e=t.find('\n',i)
        i=n if e<0 else e
    elif c in '"\'':
      j=i+1
      while j<n and t[j]!=c and t[j]!='\n':
        j+=2 if t[j]=='\\' else 1
      strs.append(t[i+1:j]); out.append('"\x00%d"'%(len(strs)-1)); i=j+1
    elif c=='[' and LONG_OPEN.match(t,i):
      m=LONG_OPEN.match(t,i)
      e=t.find(']'+m.group(1)+']',m.end())
      j=n if e<0 else e+len(m.group(1))+2
      strs.append(t[m.end():e if e>=0 else n]); out.append('"\x00%d"'%(len(strs)-1)); i=j
    else:
      out.append(c); i+=1
  return ''.join(out),strs

def lua_usage(t):
  """(norns_calls, core_modules) used by one Lua source."""
  t,strs=lua_code(t)
  mods=set('core/'+strs[int(k)][5:].replace('.','/') for k in CORE_REQ.findall(t) if re.match(r'core[/.][\w/.]+$',strs[int(k)]))
  return set(NORNS_CALL.findall(t)),mods

pats={
 'engine':re.compile(r'engine\.name\s*=\s*["\'](\w+)["\']'),
}
flags={
 'softcut':r'\bsoftcut\.\w+\(',
 'crow':r'\bcrow\.(output|input|ii|send|connect)',
 'grid':r'\bgrid\.connect',
 'arc':r'\barc\.connect',
 'midi':r'\bmidi\.connect',
 'hid':r'\bhid\.connect',
 'osc':r'\bosc\.(event|send)',
 'shell':r'(os\.execute|util\.os_capture|os\.capture|io\.popen|norns\.system_cmd)',
 '_norns':r'\b_norns\.',
 'clock':r'\bclock\.(run|sync|sleep)',
 'nb':r'require\s*\(?\s*["\']nb/',
 'lattice':r'lattice',
 'png':r'screen\.(display_png|load_png|display_image)',
 'audio_tape':r'\baudio\.tape',
 'link':r'clock\.link',
 'mods':r'norns\.hook|mods\.hook|require\s*\(?["\']core/mods',
 'keyboard':r'\bkeyboard\.(code|char)\s*=',
 'ffi':r'require\s*\(?["\']ffi',
}
flags={k:re.compile(v) for k,v in flags.items()}
def scan(root):
  res={}
  for repo in sorted(os.listdir(root)):
    p=os.path.join(root,repo); r={'norns_calls':set(),'core_modules':set(),'engines':set(),'sc_engines_defined':set(),'scx':0,'elf':0,'flags':set(),'scclasses':set()}
    for dp,dn,fn in os.walk(p):
      dn[:]=[d for d in dn if d!='.git']
      for f in fn:
        fp=os.path.join(dp,f)
        try: b=open(fp,'rb').read()
        except: continue
        if b[:4]==b'\x7fELF': r['elf']+=1
        if f.endswith('.scx') or f.endswith('.so'): r['scx']+=1
        if f.endswith('.lua'):
          t=b.decode('utf8','ignore')
          nc,cm=lua_usage(t); r['norns_calls']|=nc; r['core_modules']|=cm
          for m in pats['engine'].finditer(t): r['engines'].add(m.group(1))
          for k,rx in flags.items():
            if rx.search(t): r['flags'].add(k)
        if f.endswith('.sc'):
          t=b.decode('utf8','ignore')
          for m in re.finditer(r'Engine_(\w+)\s*:\s*CroneEngine',t): r['sc_engines_defined'].add(m.group(1))
          for c in ['Greyhole','JPverb','MiBraids','MiPlaits','MiClouds','MiRings','MiElements','MiOmi','MiMu','MiVerb','MiWarps','MiTides','DWGPlucked','Fverb','NHHall','VadimFilter','DFM1','MoogFF','MoogLadder','SVF','BMoog','Decimator','Gendy','SinOscFB','LFNoise','PlayBuf','BufRd','Pluck','Concat','FluidMFCC','FluidBufCompose','AnalogTape','ChowTape','DCompressor','PV_','Warp1','GrainBuf','TGrains','SoftClipAmp','LPG','Lores','RLPFD','Streson','NLFiltN','DiskIn','VDiskIn','Phasor','SuperSaw','Friction','StkInst','Hilbert','FreqShift','PitchShift','Tartini','Pitch(','Amplitude','Onsets','ZeroCrossing','BHiShelf','Vosim','Formlet','Klank','DynKlank','MembraneCircle','Spring','Ball','Crackle','Latoocarfian','Standard2DN','Henon','FBSineC','Dust','Sweep','LocalIn','DelayC','CombC','AllpassC','FreeVerb','GVerb']:
            if c in t: r['scclasses'].add(c)
    res[repo]=r
  return res

def write(res,path=os.path.join(HERE,'scan.json')):
  with open(path,'w') as f: json.dump({k:{kk:(sorted(vv) if isinstance(vv,set) else vv) for kk,vv in v.items()} for k,v in res.items()},f,indent=1)

def main(root):
  res=scan(root); write(res)
  n=len(res)
  print('repos',n)
  eng=collections.Counter(); 
  uses_engine=0; defines=0; 
  for k,v in res.items():
    for e in v['engines']: eng[e]+=1
    if v['engines']-{'None'}: uses_engine+=1
    if v['sc_engines_defined']: defines+=1
  print('uses any engine',uses_engine,'defines own engine',defines)
  print('top engines',eng.most_common(45))
  fc=collections.Counter(f for v in res.values() for f in v['flags'])
  print('flags',sorted(fc.items(),key=lambda x:-x[1]))
  print('ELF binaries in repos',sum(1 for v in res.values() if v['elf']),[k for k,v in res.items() if v['elf']][:30])
  print('scx/so',sum(1 for v in res.values() if v['scx']),[k for k,v in res.items() if v['scx']])
  sc=collections.Counter(c for v in res.values() for c in v['scclasses'])
  print('sc classes',sc.most_common(60))
  noeng=[k for k,v in res.items() if not (v['engines']-{'None'})]
  print('no-engine repos',len(noeng))
  print('no-engine & softcut',sum(1 for k in noeng if 'softcut' in res[k]['flags']))
  nc=collections.Counter(c for v in res.values() for c in v['norns_calls'])
  print('repos calling _norns.*',sum(1 for v in res.values() if v['norns_calls']),'distinct',len(nc),nc.most_common(20))
  cm=collections.Counter(c for v in res.values() for c in v['core_modules'])
  print('core modules required',cm.most_common(20))

if __name__=='__main__': main(sys.argv[1])
