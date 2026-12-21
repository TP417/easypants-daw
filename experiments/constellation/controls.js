const app=$('.ep-app')
const canvas=el('sky'),stage=$('.ep-stage')
let drag=null,pointers=new Map(),pinch=null,seen=true,previous=0,lastBeat=-1,studioView='space',paletteButtons=[]
const pressed=(b,v)=>b.setAttribute('aria-pressed',String(!!v))
const show=(id,key,text)=>{el(id).innerHTML=icon(key)+text}
function choose(i,remote=false){
 if(!tracks[i])return
 const from=mode==='galaxy'&&i!==focus?galaxyPivot(canvas.clientWidth):null
 focus=i
 if(native&&!remote)selectTrack(tracks[i])
 if(from)centrePlanet(from)
 refresh()
}
const currentCam=()=>mode==='galaxy'?cam:camera
function syncStrip(){
 const t=selected(),part=clip(t)
 root.style.setProperty('--current',t.color)
 $('.ep-app').style.setProperty('--tone',t.color)
 el('track').value=String(native?t.id:focus)
 el('kind').innerHTML=icon(t.kind,21)
 if(native)nativeStrip(t)
 else{
 const type=t.kind==='audio'?'Audio · '+(durationBeats(t)*60/114).toFixed(1)+'s':'MIDI · '+part.notes.filter(x=>x[0]+t.offset<32).length+' notes'
 const description=descriptions[part.id]||'Local clip'
 el('device').textContent=type+' · '+description+(t.offset?' · +'+t.offset+' beats':'')
 }
 el('device').title=el('device').textContent
 el('color').value=t.color
 el('db').textContent=levelText(t);el('lr').textContent=panText(t)
 for(const k of ['level','pan']){
  const b=el(k);b.value=t[k];b.style.setProperty('--p',(b.value-b.min)/(b.max-b.min)*100+'%')
 }
 for(const k of ['mute','solo'])pressed(el(k),t[k])
 el('remove').hidden=!t.user;el('undo').disabled=native?!transportState.canUndo:!history.length
 planets.forEach((b,i)=>{pressed(b,i===focus);b.style.opacity=audible(tracks[i])?1:.66})
}
function hints(){
 const sky=mode==='galaxy',flat=mode==='flat',mobile=canvas.clientWidth<490
 el('subtitle').textContent=(sky?'Constellation':flat?'Arrangement':'Spatial view')+'  /  '+(native?rangeLabel():'73–80')
 el('hint').textContent=sky?(action==='layout'?'Select to centre · Drag sky to orbit':'Left / right pan · Up / down level'):
 edit?'Drag clips in time · ¼ beat steps':flat?(native?'Double-click audio or notes · Shift-click notes to group':'Select a track or scrub to a beat'):(mobile?'Drag to orbit · Pinch to zoom':'Drag to orbit · Shift to pan · Scroll to zoom')
 show('unfold',sky?'unfold':'orbit',sky?'Unfold':'Galaxy')
 show('mode',sky?'move':flat?'focus':'orbit',sky?'Arrange':flat?'Seek':'Orbit')
 show('alt',sky?'settings':'move',sky?'Mix':'Move clip')
 pressed(el('mode'),sky?action==='layout':!edit);pressed(el('alt'),sky?action==='mix':edit)
 for(const id of ['minus','plus'])el(id).hidden=flat
 el('home').title=sky?'Reset view and planet positions':flat?(native?'Return to start of view':'Return to bar 73'):'Reset camera'
 el('home').setAttribute('aria-label',el('home').title)
 canvas.style.cursor=sky?'grab':edit?'ew-resize':flat?'crosshair':'grab'
}
function refresh(){
 dirty=true
 $$('[data-view]').forEach(b=>pressed(b,mode===b.dataset.view))
 pressed(el('chat'),chat);$('aside').hidden=!chat
 pressed(el('settings'),!$('.ep-settings').hidden)
 el('play').innerHTML=loading?'…':icon(active?'pause':'play',18)
 if(native)nativeTransport()
 else{
 el('play').setAttribute('aria-label',active?'Pause loop':'Play loop')
 show('take','swap',original?'Original bass':'New bass')
 el('take').title=original?'Switch to new bass':'Switch to original bass'
 }
 el('motion').checked=opts.motion;el('names').checked=opts.names
 el('stars').value=opts.density;el('height').value=opts.height
 paletteButtons.forEach(b=>pressed(b,opts.palette===b.dataset.key))
 syncStrip();hints()
}
function rebuild(){
 el('track').replaceChildren();$('.ep-nodes').replaceChildren();planets=[]
 tracks.forEach((t,i)=>{
  if(!native)el('track').add(new Option(t.name,String(i)))
  const b=document.createElement('button'),span=document.createElement('span')
  span.textContent=t.name;b.append(span);b.className='ep-planet';b.setAttribute('aria-label','Select '+t.name)
  b.onpointerdown=e=>startDrag(e,i)
  b.onclick=e=>{if(e.detail===0)choose(i)}
  b.ondblclick=()=>{choose(i);setView(studioView)}
  $('.ep-nodes').append(b);planets.push(b)
 })
 if(native)nativeOptions()
 refresh()
}
function save(){
 const state={palette:opts.palette,height:opts.height,density:opts.density,motion:opts.motion,names:opts.names,
  points:tracks.slice(0,6).map(t=>t.pos),colors:tracks.slice(0,6).map(t=>t.color)}
 window.openai?.setWidgetState?.({privateContent:state,modelContent:null})?.catch(()=>{})
}
function restore(p){
 if(!p)return
 if(Object.hasOwn(palettes,p.palette))opts.palette=p.palette
 for(const k of ['height','density'])if(Number.isFinite(p[k]))opts[k]=clamp(p[k],k==='height'?30:0,k==='height'?180:100)
 for(const k of ['motion','names'])if(typeof p[k]==='boolean')opts[k]=p[k]
 tracks.slice(0,6).forEach((t,i)=>{
  const point=p.points?.[i],color=p.colors?.[i]
  if(Array.isArray(point)&&point.length===3&&point.every(Number.isFinite))t.pos=point.map(n=>clamp(n,-1,1))
  if(point===null)t.pos=null
  if(/^#[0-9a-f]{6}$/i.test(color))t.color=color
 })
 back=null;refresh()
}
function setView(next){
 if(native)cancelEdit()
 if(!['galaxy','flat','space'].includes(next)||next===mode)return
 focusSlide=null
 const was=mode
 if(next!=='galaxy')studioView=next
 if(!native&&was==='galaxy')chat=true
 if(!native&&next==='galaxy')chat=false
 transition=opts.motion&&(was==='galaxy'||next==='galaxy')?{start:performance.now(),out:next==='galaxy',arr:studioView}:null
 mode=next;edit=false;$('.ep-settings').hidden=true;refresh()
}
function home(){
 if(mode==='galaxy'){focusSlide=null;Object.assign(cam,{yaw:0,pitch:0,zoom:1});tracks.forEach(t=>t.pos=null);save()}
 else if(mode==='flat')seek(0)
 else Object.assign(camera,{yaw:-.38,pitch:.83,x:0,y:0,zoom:1})
 dirty=true
}
function zoom(f){
 if(mode==='flat')return
 if(mode==='galaxy')focusSlide=null
 const c=currentCam();c.zoom=clamp(c.zoom*f,.48,mode==='galaxy'?2.5:4.5);dirty=true
}
function hitTrack(x,y){
 for(const [i,l,t,w,h] of labels.slice().reverse())if(x>=l&&x<=l+w&&y>=t&&y<=t+h)return {i,label:true}
 const [beat,row]=cameraFor(canvas.clientWidth,canvas.clientHeight).unproject(x,y)
 const i=order()[Math.round(row)]
 return i!==undefined&&beat>=0&&beat<=32?{i,beat}:null
}
function point(e){
 const rect=canvas.getBoundingClientRect()
 return [e.clientX-rect.left,e.clientY-rect.top]
}
function pair(){
 const [[x,y],[a,b]]=Array.from(pointers.values())
 return {d:Math.max(1,hypot(x-a,y-b)),x:(x+a)/2,y:(y+b)/2}
}
function orbitPitch(view,start,dy){
 return view==='space'?clamp(start+dy*.006,.16,1.56):clamp(start-dy*.006,-1.5,1.56)
}
function startDrag(e,index){
 if(e.button>1)return
 transition=null;dirty=true
 const [x,y]=point(e),w=canvas.clientWidth,h=canvas.clientHeight,c=currentCam()
 pointers.set(e.pointerId,[x,y]);e.currentTarget.setPointerCapture(e.pointerId)
 if(pointers.size===2){
  if(native)cancelEdit(true)
  pinch={...pair(),camera:{...c}};drag=null;focusSlide=null;return
 }
 const pan=mode!=='galaxy'&&(e.shiftKey||e.button===1)
 drag={id:e.pointerId,x,y,w,h,start:{...c},type:pan?'pan':'orbit',moved:false}
 if(pan)return
 if(mode==='galaxy'){
  if(index===undefined)index=centers.findIndex(([u,v,r])=>hypot(x-u,y-v)<=r*1.38)
  if(index>=0&&centers[index]){
   const pivot=galaxyPivot(w)
   const [px,py,r,z]=centers[index],t=tracks[index]
   Object.assign(drag,{type:'planet',i:index,px,py,r,z,pivot,level:t.level,pan:t.pan})
   focus=index
   if(native)selectTrack(t)
   refresh()
  }
  focusSlide=null
 }else{
  const hit=hitTrack(x,y)
  drag.hit=hit
  if(hit?.label){choose(hit.i);drag.type='select'}
  else if(hit&&(edit||mode==='flat')){
   choose(hit.i)
   drag.type=edit?'clip':'seek';drag.offset=selected().offset
   if(!edit)seek(hit.beat/32)
   else if(native)startClip(drag)
  }
 }
}
canvas.onpointerdown=e=>startDrag(e)
stage.onpointermove=e=>{
 if(!pointers.has(e.pointerId))return
 const [x,y]=point(e),c=currentCam()
 pointers.set(e.pointerId,[x,y])
 if(pinch&&pointers.size===2){
  const now=pair();c.zoom=pinch.camera.zoom;zoom(now.d/pinch.d)
  if(mode==='space'){
   c.x=pinch.camera.x+(now.x-pinch.x)/canvas.clientWidth
   c.y=pinch.camera.y+(now.y-pinch.y)/canvas.clientHeight
  }
  return
 }
 if(!drag||e.pointerId!==drag.id)return
 const d=drag,dx=x-d.x,dy=y-d.y
 if(!d.moved&&hypot(dx,dy)<3)return
 if(!d.moved){
  if(native&&d.type==='planet'&&action==='mix')beginMix(tracks[d.i],['level','pan'])
  if(!native&&(d.type==='clip'||(d.type==='planet'&&action==='mix')))checkpoint()
 }
 d.moved=true;dirty=true
 if(d.type==='planet'){
  const t=tracks[d.i],margin=Math.min(d.r+15,d.w*.19)
  const u=clamp(d.px+dx,margin,d.w-margin),v=clamp(d.py+dy,66,d.h-85)
  t.pos=worldPosition(u,v,d.z,d.w,d.h,d.pivot)
  if(action==='mix'){
   if(native){
    updateMix({pan:clamp(d.pan+Math.round(dx*250/d.w),-100,100),level:clamp(d.level-Math.round(dy*84/d.h)/2,-70,6)})
    return
   }
   t.pan=clamp(Math.round(d.pan+dx*250/d.w),-100,100)
   t.level=clamp(Math.round((d.level-dy*42/d.h)*2)/2,-36,6);mix()
  }
 }else if(d.type==='orbit'&&mode!=='flat'){
  c.yaw=d.start.yaw-dx*.0075;c.pitch=orbitPitch(mode,d.start.pitch,dy)
 }else if(d.type==='pan'&&mode!=='flat'){
  c.x=d.start.x+dx/d.w;c.y=d.start.y+dy/d.h
 }else if(d.type==='clip'||d.type==='seek'){
  const b=cameraFor(d.w,d.h).unproject(x,y)[0]
  if(d.type==='seek')seek(b/32)
  else if(native)previewClip(d,b)
  else{
   const t=tracks[d.hit.i]
   t.offset=clamp(Math.round((d.offset+b-d.hit.beat)*4)/4,0,t.id===12?15.75:31.75)
   syncStrip()
  }
 }
}
function drop(e){
 if(!pointers.delete(e.pointerId))return
 pinch=null
 if(!drag||drag.id!==e.pointerId)return
 const d=drag;drag=null;dirty=true
 if(native)finishEdit(d,e.type==='pointerup')
 if(!native&&d.type==='clip'&&d.moved){if(active)restart(time());toast('Clip start +'+tracks[d.hit.i].offset+' beats · Ends at loop boundary')}
 if(d.type==='planet'){
  centrePlanet(d.pivot)
  if(d.moved)save()
 }
 if(d.type==='orbit'&&!d.moved&&d.hit&&mode==='space'&&!d.hit.label){choose(d.hit.i);seek(d.hit.beat/32)}
}
stage.onpointerup=stage.onpointercancel=stage.onlostpointercapture=drop
stage.addEventListener('wheel',e=>{
 if(mode==='flat'||e.target.closest('.ep-settings'))return
 e.preventDefault()
 zoom(Math.exp(-clamp(e.deltaY,-90,90)*(e.ctrlKey?.015:.003)))
},{passive:false})
for(const b of $$('[data-view]'))b.onclick=()=>setView(b.dataset.view)
el('unfold').onclick=()=>setView(mode==='galaxy'?studioView:'galaxy')
el('mode').onclick=()=>{action='layout';edit=false;refresh()}
el('alt').onclick=()=>{if(mode==='galaxy')action='mix';else edit=true;refresh()}
el('minus').onclick=()=>zoom(.82);el('plus').onclick=()=>zoom(1.22);el('home').onclick=home
el('chat').onclick=el('hidechat').onclick=()=>{chat=!chat;refresh()}
if(!native){
el('import').onclick=()=>el('files').click()
el('files').onchange=e=>addFiles(Array.from(e.target.files))
app.ondragover=e=>{e.preventDefault();$('.ep-drop').hidden=false}
app.ondragleave=e=>{if(!app.contains(e.relatedTarget))$('.ep-drop').hidden=true}
app.ondrop=e=>{e.preventDefault();$('.ep-drop').hidden=true;addFiles(Array.from(e.dataTransfer.files))}
el('track').onchange=e=>choose(+e.target.value)
el('play').onclick=()=>active?pause():play()
el('back').onclick=()=>seek(0)
el('seek').oninput=e=>seek(e.target.value/3200)
el('take').onclick=()=>{checkpoint();switchTake()}
el('undo').onclick=undo;el('remove').onclick=remove
for(const k of ['solo','mute'])el(k).onclick=()=>{checkpoint();toggle(selected(),k)}
for(const k of ['pan','level']){
 const b=el(k)
 b.onpointerdown=()=>checkpoint()
 b.onkeydown=e=>{if(!e.repeat&&e.key.startsWith('Arrow'))checkpoint()}
 b.oninput=()=>{selected()[k]=+b.value;mix()}
 b.ondblclick=()=>{checkpoint();selected()[k]=0;mix()}
}
}
el('settings').onclick=el('close').onclick=()=>{const p=$('.ep-settings');p.hidden=!p.hidden;refresh()}
for(const key of Object.keys(palettes)){
 const b=document.createElement('button'),swatch=document.createElement('i')
 b.dataset.key=key;swatch.style.background='linear-gradient(90deg,'+palettes[key].slice(0,6).join(',')+')'
 b.append(swatch,key);$('.ep-palette').append(b);paletteButtons.push(b)
 b.onclick=()=>{opts.palette=key;tracks.forEach((t,i)=>t.color=palettes[key][i%palettes[key].length]);refresh();save()}
}
for(const [id,key] of [['motion','motion'],['names','names'],['stars','density'],['height','height']]){
 el(id).oninput=e=>{opts[key]=e.target.type==='checkbox'?e.target.checked:+e.target.value;if(key==='density')back=null;dirty=true}
 el(id).onchange=save
}
el('color').oninput=e=>{selected().color=e.target.value;syncStrip();dirty=true}
el('color').onchange=save
function respond(message,text){
 const sent=document.createElement('div'),reply=document.createElement('div')
 sent.className='ep-msg';sent.textContent=message.slice(0,95)
 reply.className='ep-reply';reply.innerHTML='<b>'+icon('spark',14)+'Easypants'+'</b>';reply.append(text)
 const log=$('.ep-convo')
 if(!native)log.replaceChildren(sent,reply)
 else{
  if(message)log.append(sent)
  log.append(reply)
  while(log.childElementCount>40)log.firstElementChild.remove()
  log.scrollTop=log.scrollHeight
 }
}
function draw(ms,forced=false){
 if(!forced)requestAnimationFrame(draw)
 if(!tracks.length||(!forced&&(!seen||document.hidden)))return
 const delta=ms-previous
 if(!dirty&&(!active&&!transition&&(mode!=='galaxy'||!opts.motion)||delta<30))return
 previous=ms
 if(opts.motion)clock+=clamp(delta*.001,0,.06)
 const [g,w,h]=fit(canvas)
 if(!w||!h)return
 const f=time(),beat=f*32
 if(mode==='galaxy'||transition)updateRadii(f,delta)
 paintStars(g,w,h)
 if(transition){
  const anim=clamp((ms-transition.start)/940),a=transition.out?1-anim:anim,goal=mode
  mode=transition.arr
  if(a<.6){
   sky(g,w,h,beat)
   g.fillStyle='rgba(2,10,28,'+clamp(a/.6)+')';g.fillRect(0,0,w,h)
  }
  planets.forEach(b=>b.hidden=true)
  if(a>.36){
   arrangement(g,w,h,beat)
   g.fillStyle='rgba(2,10,28,'+clamp(1-(a-.36)/.64)+')';g.fillRect(0,0,w,h)
  }
  morph(g,w,h,a)
  mode=goal
  if(anim>=1){transition=null;if(goal==='galaxy')sky(g,w,h,beat)}
 }else if(mode==='galaxy')sky(g,w,h,beat)
 else{planets.forEach(b=>b.hidden=true);arrangement(g,w,h,beat)}
 if(dirty||active||lastBeat!==beat)transport(f)
 lastBeat=beat;dirty=false
}
new ResizeObserver(()=>{dirty=true;hints()}).observe(canvas)
if('IntersectionObserver' in window)new IntersectionObserver(e=>{seen=e[0].isIntersecting;dirty=true}).observe(root)
if(!native)rebuild()
restore(window.openai?.widgetState?.privateContent)
window.addEventListener('openai:set_globals',e=>restore(e.detail?.globals?.widgetState?.privateContent))
requestAnimationFrame(draw)
if(globalThis.Tweak){
 const tweak=new Tweak({container:app,onChange:()=>{back=null;refresh()}})
 tweak.addToggle(opts,'motion',{label:'Orbital animation'})
 tweak.addSlider(opts,'density',{label:'Stardust',min:0,max:100})
 tweak.addSlider(opts,'height',{label:'3D elevation',min:30,max:180,unit:'%'})
}
