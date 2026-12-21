// Native session adapter. The WebKit reply is the only transport clock. One
// outstanding frame at most. Polls never advance the edit revision.
const native=true,tracks=[],song={},byId=new Map()
let anchorId=null,shownId=null,focus=0,mode='galaxy',chat=true,action='layout',edit=false,dirty=true,active=false,loading=false
let sid='',revision=0,seq=0,transportState={},pageStart=0,follow=true,rangeKey='',inFlight=false
let gesture=null,waitingSelect=null,epoch='',signatureMap=[],pendingPage=false
const selected=()=>tracks[focus],clip=t=>t,audible=t=>!t.mute&&(!active||t.routed)
const time=()=>((transportState.beat??0)-pageStart)/32
const levelText=t=>t.level<=-69.99?'−∞ dB':(t.level>0?'+':'')+t.level.toFixed(2)+' dB'
const panText=t=>abs(t.pan)<.01?'C':(+abs(t.pan).toFixed(1))+(t.pan<0?' L':' R')
const peak=t=>t.energy||0
const port=window.webkit?.messageHandlers?.studio
const connection=$('#connection')
const fixed=(v)=>+v.toFixed(3)
const nextId=()=>String(++seq)
function barAt(beat){
 let sig=signatureMap[0]||{at:0,bar:1,len:4,unit:1}
 for(const x of signatureMap)if(x.at<=beat+1e-6)sig=x
 const n=Math.floor((beat-sig.at+1e-6)/sig.len),start=sig.at+n*sig.len
 return {...sig,bar:sig.bar+n,start}
}
function signatureGrid(){
 signatureMap=[]
 for(const [at,num,den] of [[0,...song.sig],...song.signatures]){
  const p=barAt(at)
  const bar=at===0?1:p.bar+(at-p.start>.0001?1:0)
  signatureMap.push({at,bar,len:num*4/den,unit:4/den})
 }
}
function barMarks(){
 const result=[]
 let p=barAt(pageStart)
 for(let j=0;j<512&&p.start<pageStart+32;j++){
  if(p.start>=pageStart)result.push(p.start-pageStart)
  const change=signatureMap.find(x=>x.at>p.start+1e-6)
  p=barAt(Math.min(p.start+p.len,change?.at??Infinity))
 }
 return result
}
const rangeLabel=()=>barAt(pageStart).bar+'–'+barAt(pageStart+31.9999).bar
function posText(beat){
 const p=barAt(beat),units=(beat-p.start)/p.unit
 return [p.bar,1+Math.floor(units),1+Math.floor(4*(units%1))].join('.')
}
function transport(f){
 const [g,w,h]=fit($('.ep-progress canvas'))
 el('time').textContent=posText(transportState.beat)
 el('seek').value=Math.floor(clamp(f)*3200)
 el('seek').setAttribute('aria-valuetext',el('time').textContent)
 g.clearRect(0,0,w,h)
 const n=256
 for(let i=0;i<n;i++){
  const strength=tracks.reduce((sum,t)=>sum+(!t.mute?(t.peaks[i]||0)**2:0),0)
  const v=2+Math.min(1,Math.sqrt(strength)/170)*(h-6)
  g.fillStyle=i/n<f?selected().color:'#49729b';g.fillRect(i*w/n,(h-v)/2,Math.max(1,w/n-1),v)
 }
 if(f>=0&&f<=1){g.fillStyle='#fff';g.fillRect(f*(w-1),2,1.6,h-4)}
}
function disconnected(why){
 sid='';gesture=null;drag=null;active=false;waitingSelect=null
 connection.hidden=false;connection.textContent=why
}
async function call(type,fields={},base=revision){
 const request={v:1,type,id:nextId(),session:sid,baseRevision:base,...fields}
 let r
 try{r=await port.postMessage(request)}
 catch{disconnected('Disconnected · retrying…');return null}
 if(type!=='subscribe'&&request.session!==sid)return null
 if(r.error){
  if(type==='subscribe'||r.session!==sid)disconnected(r.error)
  else if(type!=='poll'){toast(r.error);rangeKey=''}
  return null
 }
 if(type!=='subscribe'&&r.session!==sid)return null
 if(type!=='subscribe'&&r.revision>revision)revision=r.revision
 if(r.applied&&r.revision===revision){
  const t=byId.get(r.applied.id)
  if(t&&t!==gesture?.track)Object.assign(t,r.applied)
  if(t===selected())syncStrip()
 }
 return r
}
function showTracks(id){
 shownId=id
 // Collapse groups initially. Selecting a child exposes its siblings too.
 const target=byId.get(id),open=new Set()
 let t=target
 for(let i=0;i<32&&t&&t.group>=0;i++){open.add(t.group);t=byId.get(t.group)}
 if(target?.kind==='group')open.add(id)
 const visible=[...byId.values()].filter(t=>t===target||((t.group<0||open.has(t.group))&&t.kind!=='master'))
 if(!visible.length)visible.push(...byId.values())
 // Start the selected part in the large central slot. Maintain stable slots
 // while selecting and orbiting, and keep arrangement order independent.
 const hero=visible.findIndex(t=>t.id===anchorId)
 if(hero>0)visible.unshift(...visible.splice(hero,1))
 const index=Math.max(0,visible.indexOf(target))
 if(visible.length!==tracks.length||visible.some((t,i)=>tracks[i]!==t)){
  tracks.splice(0,tracks.length,...visible);focus=index;focusSlide=null;centers=[];labels=[];rebuild()
 }else if(index!==focus)choose(index,true)
}
function snapshot(r){
 if(r.project.error){disconnected(r.project.error);return false}
 const same=!!sid&&sid===r.session,previousTracks=same?new Map(byId):new Map()
 sid=r.session;revision=r.revision
 Object.assign(song,r.project)
 signatureGrid()
 byId.clear();tracks.length=0;rangeKey='';gesture=null;drag=null;pointers.clear();waitingSelect=null
 shownId=null
 if(!same||!song.tracks.some(t=>t.id===anchorId))anchorId=r.frame.selected
 transportState=r.frame
 if(!same)follow=true
 if(follow)pageStart=32*Math.floor((r.frame.beat+.0001)/32)
 epoch='';transition=null;focusSlide=null
 const anchorIndex=song.tracks.findIndex(x=>x.id===anchorId)
 for(const [i,t] of song.tracks.entries()){
  t.fullName=t.name
  t.name=t.name.split(/\s+•\s+/)[0]

  const old=previousTracks.get(t.id)
  byId.set(t.id,Object.assign(t,{index:i,color:old?.color??palettes[opts.palette][(t.id===anchorId?0:i<anchorIndex?i+1:i)%10],notes:[],clips:[],peaks:Array(256).fill(0),
   pos:old?.pos??null,offset:0,span:32,rms:0,routed:true,level:0,pan:0,mute:false,solo:false}))
 }
 $('.ep-song').textContent=song.name
 $('.ep-song').title=[song.name,...song.warnings].join('\n')
 connection.hidden=true
 if(song.warnings.length)toast(song.warnings.length+' engine notes · see Classic → View → Log')
 applyFrame(r)
 welcome()
 if(same&&r.frame.noticeId&&r.frame.noticeId!==lastNotice){lastNotice=r.frame.noticeId;toast(r.frame.notice)}
 return true
}
let lastNotice=0
function applyFrame(r){
 if(r.revision<revision)return
 if(selection&&(selection.base!==r.revision||selection.session!==sid))clearNotes()
 const f=r.frame,old=transportState
 if(f.noticeId!==old.noticeId&&f.notice){lastNotice=f.noticeId;toast(f.notice)}
 if(f.focus?.token!==old.focus?.token)dirty=true
 song.end=f.end
 if(old.ready!==f.ready||old.total!==f.total||old===f)
  $('.ep-song').textContent=song.name+(f.ready<f.total?' · Loading '+f.ready+'/'+f.total:'')
 if(f.agent&&f.agent!==old.agent)toast(f.agent)
 revision=r.revision;transportState=f;active=f.playing
 showReview(f)
 if(follow&&!drag&&(f.beat<pageStart-.04||f.beat>=pageStart+32))
  pageStart=32*Math.floor((f.beat+.00001)/32)
 let changed=f.focus?.token!==old.focus?.token||old.dirty!==f.dirty||old.canUndo!==f.canUndo||old.playing!==f.playing||old.loop!==f.loop||
  old.device!==f.device||old.bpm!==f.bpm||old.a!==f.a||old.b!==f.b
 for(const v of f.mix){
  const t=byId.get(v.id)
  if(!t){disconnected('Updating tracks…');return}
  if(t!==gesture?.track){
   if(['level','pan','mute','solo','routed'].some(k=>t[k]!==v[k]))changed=true
   Object.assign(t,v)
  }
  if(f.epoch!==epoch)t.energy=0
  t.rms=hypot(...v.lr)/Math.SQRT2
 }
 epoch=f.epoch
 if(waitingSelect===null&&!drag&&!gesture&&(shownId!==f.selected||selected()?.id!==f.selected))showTracks(f.selected)
 if(changed)refresh()
 if(old.beat!==f.beat)dirty=true
}
function setRange(r){
 for(const t of byId.values()){t.clips=[];t.notes=[];t.peaks.fill(0)}
 for(const c of r.clips){
  const t=byId.get(c.trackId)
  if(!t)continue
  t.clips.push(c)
  if(c.notes)for(const n of c.notes){
   const note=[n[0]-pageStart,...n.slice(1,9),c,n[9]]
   t.notes.push(note)
   if(c.disabled||!n[5]||c.frozen)continue
   for(let i=Math.max(0,Math.floor(note[0]*8));i<Math.min(256,(note[0]+note[1])*8);i++)t.peaks[i]=Math.max(t.peaks[i],n[3]*.75)
  }
  if(c.peaks)c.peaks.forEach((v,i)=>{
   const k=Math.floor((c.from-pageStart+(i+.5)*(c.until-c.from)/c.peaks.length)*8)
   t.peaks[k]=Math.max(t.peaks[k]||0,v)
  })
 }
 if(r.limited)toast('Dense section · some details omitted')
 pendingPage=r.pending;refresh()
 // Publish the canvas and the DOM labels together on a page change. WebKit
 // can temporarily throttle animation frames when switching windows.
 if(mode!=='galaxy')draw(performance.now(),true)
}
async function tick(){
 if(inFlight)return
 inFlight=true
 try{
  if(!port){disconnected('Disconnected · open Constellation in Classic');return}
  if(!sid){
   const r=await call('subscribe')
   if(!r||!snapshot(r))return
  }else{
   const r=await call('poll')
   if(!r)return
   if(r.frame.structure!==transportState.structure){
    const fresh=await call('describe')
    if(!fresh||!snapshot(fresh))return
   }else applyFrame(r)
  }
  const key=[sid,revision,pageStart,transportState.previewEpoch].join('/')
  if(!drag&&!gesture&&(key!==rangeKey||pendingPage&&transportState.ready!==lastReady&&
     (transportState.ready===transportState.total||performance.now()-lastRange>350))){
   lastReady=transportState.ready;lastRange=performance.now()
   const r=await call('range',{from:pageStart,bins:512})
   if(r&&r.from===pageStart&&r.revision===revision&&key===[sid,revision,pageStart,transportState.previewEpoch].join('/')){
    rangeKey=key;setRange(r)
   }
  }
 }finally{inFlight=false}
}
let lastReady=-1,lastRange=0
