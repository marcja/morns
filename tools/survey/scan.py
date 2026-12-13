import os,re,sys,json,collections
root=sys.argv[1]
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
res={}
for repo in sorted(os.listdir(root)):
  p=os.path.join(root,repo); r={'engines':set(),'sc_engines_defined':set(),'scx':0,'elf':0,'flags':set(),'scclasses':set()}
  for dp,dn,fn in os.walk(p):
    if '.git' in dp: continue
    for f in fn:
      fp=os.path.join(dp,f)
      try: b=open(fp,'rb').read()
      except: continue
      if b[:4]==b'\x7fELF': r['elf']+=1
      if f.endswith('.scx') or f.endswith('.so'): r['scx']+=1
      if f.endswith('.lua'):
        t=b.decode('utf8','ignore')
        for m in pats['engine'].finditer(t): r['engines'].add(m.group(1))
        for k,rx in flags.items():
          if rx.search(t): r['flags'].add(k)
      if f.endswith('.sc'):
        t=b.decode('utf8','ignore')
        for m in re.finditer(r'Engine_(\w+)\s*:\s*CroneEngine',t): r['sc_engines_defined'].add(m.group(1))
        for c in ['Greyhole','JPverb','MiBraids','MiPlaits','MiClouds','MiRings','MiElements','MiOmi','MiMu','MiVerb','MiWarps','MiTides','DWGPlucked','Fverb','NHHall','VadimFilter','DFM1','MoogFF','MoogLadder','SVF','BMoog','Decimator','Gendy','SinOscFB','LFNoise','PlayBuf','BufRd','Pluck','Concat','FluidMFCC','FluidBufCompose','AnalogTape','ChowTape','DCompressor','PV_','Warp1','GrainBuf','TGrains','SoftClipAmp','LPG','Lores','RLPFD','Streson','NLFiltN','DiskIn','VDiskIn','Phasor','SuperSaw','Friction','StkInst','Hilbert','FreqShift','PitchShift','Tartini','Pitch(','Amplitude','Onsets','ZeroCrossing','BHiShelf','Vosim','Formlet','Klank','DynKlank','MembraneCircle','Spring','Ball','Crackle','Latoocarfian','Standard2DN','Henon','FBSineC','Dust','Sweep','LocalIn','DelayC','CombC','AllpassC','FreeVerb','GVerb']:
          if c in t: r['scclasses'].add(c)
  res[repo]=r
json.dump({k:{kk:(sorted(vv) if isinstance(vv,set) else vv) for kk,vv in v.items()} for k,v in res.items()},open('scan.json','w'),indent=1)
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
