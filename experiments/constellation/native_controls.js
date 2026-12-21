function nativeOptions(){
 for(const t of byId.values())el('track').add(new Option((t.group>=0?'↳ ':'')+t.name,String(t.id)))
}
function nativeStrip(t){
 const type=t.kind==='midi'?t.notes.filter(n=>n[5]&&!n[9].disabled).length+' notes':t.kind==='audio'?
  t.clips.length+' audio clip'+(t.clips.length===1?'':'s'):t.kind
 const chain=t.devices.map(d=>(d.loaded?'':'⚠ ')+d.name+' '+d.format).join(' → ')
 const missing=t.clips.some(c=>c.missing)
 el('kind').innerHTML=icon(t.kind==='midi'?'midi':t.kind==='audio'?'audio':'settings',21)
 el('device').textContent=[missing?'Missing media':'',t.frozen?'Frozen':'',type,
  t.name!==t.fullName?t.fullName:'',chain].filter(Boolean).join(' · ')
 for(const k of ['level','pan','solo','mute']){
  el(k).disabled=t.locked.includes(k)
  el(k).title=el(k).disabled?'Automated or unavailable':k
 }
 if(t.locked.some(k=>k==='level'||k==='pan'))el('device').textContent+=' · Automation locked'
}
// Show only requests acknowledged by the engine. Preview is a reversible
// native mixer gesture and belongs to this window until kept or discarded.
const review=document.createElement('div')
review.className='ep-settings ep-review';review.hidden=true
review.innerHTML=`<section><strong></strong><p></p><button data-action="why">Why this suggestion?</button><footer>
 <button data-action="dismiss">Dismiss</button>
 <button data-action="preview">Preview</button>
 <button data-action="keep">Keep</button>
 </footer></section><section><label>Capturing master <progress max="3"></progress></label>
 <button data-action="cancel">Cancel capture</button></section>`
stage.append(review)
let lastReview=''
function showReview(f){
 const [proposal,capture]=review.children,p=f.proposal
 const home=chat?$('aside'):stage
 if(home!==review.parentElement){
  if(chat)home.insertBefore(review,el('focusInfo'))
  else home.append(review)
 }
 review.hidden=!p.id&&!f.capture
 proposal.hidden=!p.id;capture.hidden=!f.capture
 if(p.id){
  proposal.querySelector('strong').textContent=(p.preview?'Previewing · ':'Proposal · ')+(p.title||p.name)
  proposal.querySelector('p').textContent=p.detail||levelText({level:p.oldLevel})+' / '+panText({pan:p.oldPan})+' → '+levelText(p)+' / '+panText(p)
  proposal.querySelector('[data-action=preview]').textContent=p.preview?'Original':'Preview'
 }
 if(f.capture)capture.querySelector('progress').value=f.captureSeconds
 const key=chat&&p.id?p.id+'/'+p.preview:''
 if(key&&key!==lastReview){
  // The proposal and focus summary reduce chat height after the reply.
  // Reveal its final line once, without fighting someone scrolling back.
  requestAnimationFrame(()=>{const log=$('.ep-convo');log.scrollTop=log.scrollHeight})
 }
 lastReview=key
}
review.onclick=e=>{
 const action=e.target.dataset.action
 if(!action)return
 if(action==='why')return openWisdom('Evidence')
 if(action==='cancel')return call('cancelListen',{capture:transportState.capture})
 const p=transportState.proposal
 call('review',{proposal:p.id,action:action==='preview'&&p.preview?'original':action}).then(ok=>{
  if(!ok)return
  if(action==='keep')toast('Kept · Undo with ⌘Z')
  if(action==='preview'&&p.title&&!active&&!p.preview)call('play')
 })
}
function nativeTransport(){
 const f=transportState
 updateWisdom(f)
 updateWelcome()
 el('play').disabled=!f.device
 el('play').setAttribute('aria-label',active?'Stop':'Play')
 $('.ep-time span').textContent=f.device?fixed(f.bpm)+' BPM':'No device'
 el('take').textContent=f.loop?'Loop '+barAt(f.a).bar+'–'+barAt(f.b-.001).bar:'Loop view'
 el('take').title='Toggle loop for the visible 32 beats'
 el('take').setAttribute('aria-label',el('take').title)
 pressed(el('take'),f.loop);pressed(el('follow'),follow)
 el('prev').disabled=pageStart===0
 el('next').disabled=pageStart+32>=song.end
}
function setPage(at){
 follow=false;pageStart=Math.max(0,at);refresh()
}
function seek(f){return call('locate',{beat:pageStart+32*clamp(f,0,.99999)})}
function selectTrack(t){
 waitingSelect=t.id
 return call('select',{trackId:t.id}).finally(()=>{if(waitingSelect===t.id)waitingSelect=null})
}
function beginMix(t,fields){
 if(gesture||!sid)return
 const keys=fields.filter(k=>!t.locked.includes(k))
 if(!keys.length){toast('Automated controls are read-only');return}
 const values=Object.fromEntries(keys.map(k=>[k,clamp(t[k],k==='pan'?-100:-70,k==='pan'?100:6)]))
 const g=gesture={track:t,values,keys,gesture:nextId(),base:revision,session:sid,last:0,updated:false}
 g.ready=call('mix.begin',{gesture:g.gesture,trackId:t.id,values},g.base)
 g.ready.then(r=>{if(!r&&gesture===g)gesture=null})
}
function updateMix(values){
 const g=gesture
 if(!g)return
 for(const k of g.keys)g.track[k]=g.values[k]=values[k]
 g.updated=true
 syncStrip();dirty=true
 const now=performance.now()
 if(now-g.last<33||g.previewing)return
 g.previewing=true;g.last=now
 g.ready.then(ok=>ok&&gesture===g&&call('mix.preview',{trackId:g.track.id,gesture:g.gesture,values:g.values},g.base))
  .finally(()=>g.previewing=false)
}
async function finishMix(commit){
 const g=gesture
 if(!g)return
 gesture=null
 if(!await g.ready||sid!==g.session)return
 const end=commit&&g.updated
 const result=await call(end?'mix.commit':'mix.cancel',{trackId:g.track.id,gesture:g.gesture,values:g.values},g.base)
 if(!result)await call('mix.cancel',{trackId:g.track.id,gesture:g.gesture})
 return result
}
function cancelEdit(keepPointers=false){
 clearNotes()
 if(!drag&&!gesture)return
 if(drag?.clip)drag.clip.shift=0
 drag=null;pinch=null;dirty=true
 if(!keepPointers)pointers.clear()
 finishMix(false)
}
function finishEdit(d,commit){
 if(d.type==='planet')finishMix(commit)
 if(!d.clip)return
 const c=d.clip
 if(commit&&d.moved&&c.shift&&d.session===sid)
  call('move',{trackId:c.trackId,clip:c.id,start:c.start+c.shift},d.revision)
 c.shift=0
}
function startClip(d){
 const beat=pageStart+d.hit.beat
 const c=selected().clips.find(c=>c.start<=beat&&beat<c.end&&!c.frozen&&!c.disabled&&!c.missing)
 if(!c){d.type='select';toast('Choose an active, unfrozen clip');return}
 Object.assign(d,{clip:c,session:sid,revision})
}
function previewClip(d,b){
 d.clip.shift=Math.max(-d.clip.start,Math.round((b-d.hit.beat)*4)/4)
}
function drawLane(g,m,k,t,i,beat,lift,quad){
 const {project:P,flat,n}=m,c=t.color
 for(let b=0;b<32;b++)line(g,P(b,k-.44),P(b,k+.44),'#8ecbff18',.7)
 for(const b of barMarks())line(g,P(b,k-.44),P(b,k+.44),'#a9e2ff47')
 const f=transportState.focus
 if(f?.active && t.index>=f.first && t.index<=f.last && !f.clips.length){
  const a=Math.max(0,f.from-pageStart),b=Math.min(32,f.to-pageStart)
  if(b>a)poly(g,quad(a,b,k-.46,k+.46),'#8fdeff30','#c9f7ff',1.5)
 }
 for(const clip of t.clips){
  if(clip.inactive||clip.frozen&&clip.kind==='midi')continue
  g.save()
  const shift=clip.shift||0,a=Math.max(0,clip.start+shift-pageStart),b=Math.min(32,clip.end+shift-pageStart)
  if(a>=b){g.restore();continue}
  const dim=clip.disabled||!audible(t)
  if(dim)g.globalAlpha=.32
  const colour=clip.missing?'#ff927b':c
  poly(g,quad(a,b,k-.426,k+.426),colour+(i===focus?'38':'1e'),colour+'99',.85)
  if(f?.clips.includes(clip.id))poly(g,quad(a,b,k-.426,k+.426),'#a7ebff22','#e8fbff',1.5)
  if(clip.missing||clip.pending||clip.disabled||shift){
   const [x,y]=P(a,k)
   g.font='11px -apple-system,sans-serif';g.textAlign='left';g.fillStyle=colour
   g.fillText(clip.missing?'Missing media':clip.pending?'Loading…':clip.disabled?'Disabled':(shift>0?'+':'')+shift+' beats',x+5,y-6)
  }
  if(clip.peaks){
   const top=[],base=[],p=clip.peaks
   p.forEach((v,j)=>{
    const at=clip.from+shift-pageStart+(j+.5)*(clip.until-clip.from)/p.length
    if(at<0||at>=32)return
    const h=v/100
    if(flat){
     const [x,y]=P(at,k),half=h*.39*(m.bottom-m.top)/n
     line(g,[x,y-half],[x,y+half],c,Math.max(1,(m.project(b,0)[0]-m.project(a,0)[0])/p.length*.78))
    }else{
     const high=P(at,k,h*lift*.86+.022),low=P(at,k+.25)
     top.push(high);base.push(low)
     line(g,P(at,k-.26),high,c+'73',.86);line(g,low,high,c+'af',.95)
    }
   })
   if(top.length){poly(g,[...top,...base.reverse()],c+'3d');g.beginPath();for(const p of top)g.lineTo(p[0],p[1]);g.strokeStyle=c;g.stroke()}
  }
  g.restore()
 }
 const keys=[...new Set(t.notes.map(n=>n[2]))].sort((a,b)=>a-b)
 for(const [at,duration,key,vel,id,enabled,prob,off,local,clip,length] of t.notes){
  if(clip.frozen)continue
  const start=at+(clip.shift||0),b=Math.max(0,start),e=Math.min(32,start+duration)
  if(b>=e)continue
  const row=k+(keys.length>1?.5-keys.indexOf(key)/(keys.length-1):0)*.55
  const on=enabled&&!clip.disabled&&audible(t),hot=active&&on&&beat>=b&&beat<e
  g.save();g.globalAlpha=on?1:.24
  if(flat){
   const [x,y]=P(b,row),[end]=P(e,row)
   g.fillStyle=hot?'white':c;g.beginPath();g.roundRect(x+.5,y-2.45,Math.max(1.5,end-x-1),4.9,1.3);g.fill()
   if(hot)glow(g,x,y,12,c,.57)
   if((selection?.clip===clip.id&&selection.notes?.has(id))||(f?.clips.includes(clip.id)&&f.notes.includes(id))){
    g.strokeStyle='#fff';g.lineWidth=1.4;g.strokeRect(x-.7,y-3.9,Math.max(3,end-x+1),7.8)
   }
   if(enabled&&!clip.disabled&&id!=='-1')noteHits.push({x,y,end,id,t,key,vel,clip,local,length})
  }else noteBox(g,P,b,Math.min(32,Math.max(b+.06,e-.018)),row-.092,row+.092,.31*lift*vel/115,c,hot)
  g.restore()
 }
}
let noteHits=[],selection=null
const editor=document.createElement('form')
editor.className='ep-settings ep-edit';editor.hidden=true
editor.innerHTML='<strong></strong><div></div><small></small><footer><button type="button">Cancel</button><button type="submit">Apply</button></footer>'
stage.append(editor)
function clearNotes(){
 editor.hidden=true;selection=null;dirty=true
}
editor.querySelector('button').onclick=clearNotes
function hitNote(e){
 const [x,y]=point(e)
 return noteHits.filter(h=>x>=h.x-1&&x<=h.end+1&&abs(y-h.y)<4)
  .sort((a,b)=>abs(y-a.y)-abs(y-b.y)||abs(x-a.x)-abs(x-b.x))[0]
}
function editField(title,value,min,max,step='any'){
 const label=document.createElement('label'),box=document.createElement('input')
 label.textContent=title
 Object.assign(box,{type:'number',value,step,required:true})
 if(min!=null)box.min=min
 if(max!=null)box.max=max
 label.append(box);editor.querySelector('div').append(label);return box
}
function pickAudio(c){
 if(!c.canTrim||c.missing||c.pending)return toast('Trim needs loaded, unwarped audio without loops or protected edges')
 call('focusClip',{trackId:c.trackId,clip:c.id,notes:[]})
 const captured=selection={clip:c.id,base:revision,session:sid}
 $('.ep-settings').hidden=true
 editor.querySelector('strong').textContent='Trim and fade · '+byId.get(c.trackId).name
 editor.querySelector('small').textContent='Amounts in beats. Trimming keeps the remaining audio in place.'
 editor.querySelector('div').replaceChildren()
 const length=c.end-c.start
 const left=editField('Cut from start',0,0,length),right=editField('Cut from end',0,0,length)
 const fadeIn=editField('Fade in',c.fades?c.fadeIn:0,0,length),fadeOut=editField('Fade out',c.fades?c.fadeOut:0,0,length)
 editor.hidden=false;dirty=true
 editor.onsubmit=async event=>{
  event.preventDefault()
  if(selection!==captured||sid!==captured.session)return
  const r=await call('trim',{trackId:c.trackId,clip:c.id,left:+left.value,right:+right.value,
   fadeIn:+fadeIn.value,fadeOut:+fadeOut.value},captured.base)
  if(r&&selection===captured)clearNotes()
 }
}
function pickNote(e,add){
 if(mode!=='flat'||edit)return
 const hit=hitNote(e)
 if(!hit)return
 const {clip,id}=hit
 if(!add||!selection?.notes||selection.clip!==clip.id||selection.base!==revision)
  selection={clip:clip.id,base:revision,session:sid,notes:new Map()}
 const notes=selection.notes
 if(notes.has(id))notes.delete(id)
 else if(notes.size<64)notes.set(id,hit)
 else return toast('Select up to 64 notes')
 call('focusClip',{trackId:clip.trackId,clip:clip.id,notes:[...notes.keys()]})
 if(!notes.size)return clearNotes()
 $('.ep-settings').hidden=true
 const one=notes.values().next().value,multi=notes.size>1
 editor.querySelector('strong').textContent=(multi?notes.size+' notes · relative changes':'Edit MIDI note')+(clip.loop?' · repeats':'')
 editor.querySelector('small').textContent=clip.loop?'Edits affect all repeats. Shift-click to add notes.':'Shift-click notes in this clip to edit together.'
 editor.querySelector('div').replaceChildren()
 const input=(title,value,min,max,step)=>editField(title,multi?0:value,multi?null:min,multi?null:max,step)
 const pitch=input(multi?'Semitones ±':'Pitch',one.key,0,127,1)
 const velocity=input(multi?'Velocity ±':'Velocity',one.vel,1,127)
 const time=input(multi?'Shift (beats)':'Clip beat (0-based)',one.local)
 const duration=input(multi?'Length ± (beats)':'Length (beats)',one.length,0)
 editor.hidden=false;dirty=true
 const captured=selection
 editor.onsubmit=async event=>{
  event.preventDefault()
  if(selection!==captured||sid!==captured.session)return
  const changes=[...notes.values()].map(n=>({
   noteId:n.id,key:+pitch.value+(multi?n.key:0),velocity:+velocity.value+(multi?n.vel:0),
   time:+time.value+(multi?n.local:0),duration:+duration.value+(multi?n.length:0)
  }))
  const result=await call('note',{trackId:clip.trackId,clip:clip.id,notes:changes},captured.base)
  if(result&&selection===captured)clearNotes()
 }
}
canvas.ondblclick=e=>{
 if(mode!=='flat'||edit||e.shiftKey)return
 const hit=hitTrack(...point(e))
 if(!hit||hit.label)return
 const at=pageStart+hit.beat
 const c=tracks[hit.i].clips.find(c=>c.kind==='audio'&&!c.inactive&&!c.disabled&&c.start<=at&&at<c.end)
 if(c)pickAudio(c)
 else pickNote(e,false)
}
canvas.addEventListener('pointerdown',e=>{
 if(mode!=='flat'||edit||e.button!==0||!hitNote(e))return
 e.stopImmediatePropagation()
 if(e.shiftKey)pickNote(e,true)
},true)
el('level').min=-70;el('level').step=.1
el('level').setAttribute('aria-label','Track level in dB')
el('track').onchange=e=>{const t=byId.get(+e.target.value);showTracks(t.id);selectTrack(t)}
el('play').onclick=()=>call(active?'stop':'play')
el('back').onclick=()=>seek(0)
el('seek').oninput=e=>seek(+e.target.value/3200)
el('prev').onclick=()=>setPage(pageStart-32)
el('next').onclick=()=>setPage(pageStart+32)
el('follow').onclick=()=>{follow=!follow;refresh()}
el('take').onclick=()=>call('loop',{on:!transportState.loop,a:pageStart,b:pageStart+32})
el('undo').onclick=()=>call('undo')
for(const k of ['mute','solo'])el(k).onclick=()=>call('mix',{trackId:selected().id,values:{[k]:!selected()[k]}})
for(const k of ['pan','level']){
 const b=el(k)
 b.onpointerdown=e=>{if(e.button===0){b.setPointerCapture(e.pointerId);beginMix(selected(),[k])}}
 b.oninput=()=>{
  if(!gesture)beginMix(selected(),[k])
  updateMix({[k]:+b.value})
 }
 b.onchange=b.onpointerup=()=>finishMix(true)
 b.onpointercancel=b.onlostpointercapture=()=>finishMix(false)
 b.ondblclick=()=>call('mix',{trackId:selected().id,values:{[k]:0}})
}
el('classic').onclick=()=>call('classic')
el('open').onclick=()=>call('openSet')
el('save').onclick=()=>call('saveProject')
el('export').onclick=()=>call('exportSong')
el('import').title='Import audio on a new track at the playhead'
el('import').onclick=()=>call('importAudio')
app.ondragover=app.ondrop=e=>{e.preventDefault();if(e.type==='drop')toast('Choose Audio to import with the native file picker')}
window.addEventListener('blur',cancelEdit)
window.addEventListener('keydown',e=>{
 if(e.target.closest('#wisdom'))return
 if(e.key==='Escape'){cancelEdit();editor.hidden=true}
 if(e.target.matches('input,select,textarea')||!sid)return
 if(e.key===' '){e.preventDefault();el('play').click()}
 if((e.metaKey||e.ctrlKey)&&e.key.toLowerCase()==='z'){e.preventDefault();call(e.shiftKey?'redo':'undo')}
})
async function command(text){
 const q=text.toLowerCase().replaceAll('−','-').trim(),t=selected()
 if(!t)return 'Open a Set first.'
 if(['classic','open classic','show classic','open editor'].includes(q))
  return await call('classic')?'Classic is open. Double-click a region for the editor.':'Classic is unavailable.'
 if(['open','open set','open project'].includes(q)){el('open').click();return 'Choose a project or a Live Set in the file picker.'}
 if(/^(save|save project)$/.test(q)){el('save').click();return 'Choose a name for a new project or save the open one.'}
 if(/^(export|export wav|export audio)$/.test(q)){el('export').click();return 'Choose where to save your stereo WAV.'}
 if(/^(new|new project|start over)$/.test(q)){await call('startBlank');return 'Opening a blank project.'}
 if(/^(open demo|night ferry)$/.test(q)){await call('demo');return 'Opening the demo.'}
 if(/^(make|add|create|write|give me) (me )?(a |some |an? |the )?(house )?(beat|drums|drum beat|bassline|bass line|bass|chords|keys)[.!]?$/.test(q))
  return suggest(q.includes('bass')?'bass':q.includes('chord')||q.includes('keys')?'chords':'beat')
 if(/^(make|add|create|give me|duplicate|repeat|insert)\b.*\b(breakdown|without (the )?drums|no drums|leave (the )?drums out)\b/.test(q))
  return suggest('breakdown')
 if(/^(duplicate|repeat) (this |the |my )?(selection|passage|section|loop|these bars)[.!]?$/.test(q))return suggest('repeat')
 const musical=q.match(/^(humanize|humanise|tighten|soften|swing|add swing to) (?:the )?(.+?)[.!]?$/)
 if(musical){
  const match=musical[2].replace(/^hi[- ]?/,'')
  const lane=['it','selected','selection','notes','this','this track'].includes(match)?t:
    [...byId.values()].find(v=>v.name.toLowerCase()===match)
  if(!lane)return 'Select a MIDI track and try “humanize selected”.'
  return suggest(musical[1].startsWith('human')?'humanize':musical[1]==='tighten'?'tighten':musical[1]==='soften'?'softer':'swing',lane)
 }
 if(q==='redo')return await call('redo')?'Redone.':'Nothing to redo.'
 if(q==='what is selected'||q==='what is selected?')return t.fullName+' · '+el('device').textContent
 if(q==='undo')return await call('undo')?'Undone.':'Undo unavailable.'
 if(['play','stop','pause'].includes(q))return await call(q==='play'?'play':'stop')?(q==='play'?'Playing.':'Stopped.'):'Transport unavailable.'
 const bar=q.match(/^bar (\d+)$/)
 if(bar){
  const b=+bar[1],sig=signatureMap.filter(s=>s.bar<=b).at(-1)
  if(sig&&await call('locate',{beat:sig.at+(b-sig.bar)*sig.len})){follow=true;return 'Located bar '+b+'.'}
 }
 const choose=q.match(/^(?:select|find|show) (?:the )?(.+)$/)
 if(choose){
  const candidates=[...byId.values()].filter(t=>(t.name+' '+t.fullName).toLowerCase().includes(choose[1]))
  const exact=candidates.find(t=>t.name.toLowerCase()===choose[1])
  if(!exact&&candidates.length!==1)return candidates.length?'Which track? '+candidates.map(t=>t.name).join(', '):'I couldn’t find that track.'
  const match=exact||candidates[0]
  return await selectTrack(match)?'Selected '+match.fullName+'.':'That track is no longer available.'
 }
 if(q==='loop selection'||q==='loop view'){
  const r=await call('loop',{on:true,a:pageStart,b:pageStart+32})
  return r?'Looping bars '+rangeLabel()+'.':'Couldn’t set the loop.'
 }
 const trim=q.match(/^(lower|raise) (?:the )?selected(?: [\w ]+)? ([\d.]+) *db$/)
 const pan=q.match(/^pan selected (\d+) (left|right)$/)
 let values
 if(trim&&q.includes('selected bass')&&!t.fullName.toLowerCase().includes('bass'))return 'Select the bass part first.'
 if(trim)values={level:t.level+(trim[1]==='lower'?-1:1)*Number(trim[2])}
 if(pan)values={pan:+pan[1]*(pan[2]==='left'?-1:1)}
 if(/^(un)?(solo|mute) selected$/.test(q))values={[q.includes('solo')?'solo':'mute']:!q.startsWith('un')}
 if(!values)return 'Try “make a beat”, “add chords”, “select bass”, “humanize selected” or “lower selected 2 dB”. Connect AI for free-form questions.'
 const r=await call('mix',{trackId:t.id,values})
 if(!r)return 'Edit declined. Check the selected control and revision.'
 return t.name+' · '+levelText(r.applied)+' · '+panText(r.applied)+(r.applied.mute?' · muted':'')+(r.applied.solo?' · solo':'')+' · revision '+r.revision
}
let asking=false,chatSet='',provider='',connecting=false
const providerName=id=>id==='gpt'?'GPT':id==='claude'?'Claude':'Local'
const connections=el('providers')
let requestedConnections=false
window.addEventListener('easy-pants-chat',()=>{
 chat=true;connections.hidden=true;refresh();el('prompt').focus()
})
window.addEventListener('easy-pants-connect',()=>{
 if(!chatSet){requestedConnections=true;return}
 chat=true;connections.hidden=false;chatMode();refresh()
})
function chatMode(){
 $('.ep-suggest').hidden=!!provider
 el('prompt').placeholder=provider?'Ask '+providerName(provider)+' about your mix':'Try “add chords”'
 el('assistant').textContent=provider?providerName(provider)+' •':'Connect AI'
 el('assistant').title=provider?'Connected via '+(provider==='gpt'?'Codex':'Claude Code')+' · Manage connection':'Connect to Claude or GPT'
 el('local').hidden=!provider
 el('assistant').setAttribute('aria-expanded',String(!connections.hidden))
 for(const key of ['gpt','claude']){
  el(key).disabled=key===provider||connecting
  el(key).textContent=(key===provider?'Connected to ':'Connect to ')+providerName(key)
 }
 el('local').disabled=connecting
 el('connectCancel').hidden=!connecting
 el('connectStatus').textContent=provider?providerName(provider)+' is connected for this project.':'Uses Claude Code or Codex CLI. Connecting sends no music or messages.'
}
el('assistant').onclick=()=>{
 connections.hidden=!connections.hidden
 chatMode()
}
async function connect(id,login=false){
 if(connecting||asking||!sid)return
 const session=sid
 connecting=true
 chatMode()
 el('login').hidden=true
 el('connectStatus').textContent=login?'Finish signing in with your browser…':'Checking '+providerName(id)+' sign-in…'
 try{
  const result=await port.postMessage({type:!id?'chat.disconnect':login?'chat.login':'chat.connect',provider:id,session})
  if(session!==sid)return
  connecting=false
  chatMode()
  if(result.connected===id||result.local){
   provider=id
   connections.hidden=true
   chatMode()
   respond('',id?providerName(id)+' is connected via '+(id==='gpt'?'Codex':'Claude Code')+'. Your first send will ask permission. Mix suggestions are yours to preview and keep.':'Local controls are on. The provider conversation has been cleared.')
   return
  }
  el('connectStatus').textContent=result.answer||'Couldn’t connect. Try again.'
  if(result.setup){
   el('login').textContent=(id==='gpt'?'Codex CLI':'Claude Code')+' setup guide ↗'
   el('login').hidden=false
   el('login').onclick=async()=>{
    try{
     const guide=await port.postMessage({type:'chat.setup',provider:id,session})
     if(session===sid)el('connectStatus').textContent=guide.answer
    }catch{el('connectStatus').textContent='Couldn’t open the setup guide.'}
   }
  }else if(result.login){
   el('login').textContent='Sign in to '+providerName(id)
   el('login').hidden=false
   el('login').onclick=()=>connect(id,true)
  }
 }catch{
  connecting=false;chatMode()
  el('connectStatus').textContent='Connection interrupted. Try again.'
 }
}
for(const id of ['gpt','claude'])el(id).onclick=()=>connect(id)
el('local').onclick=()=>connect('')
el('connectCancel').onclick=()=>port.postMessage({type:'chat.cancel'})
function welcome(){
 if(sid===chatSet)return
 chatSet=sid
 const log=$('.ep-convo')
 log.replaceChildren()
 provider='';connecting=false;connections.hidden=true;el('login').hidden=true;chatMode()
 if(requestedConnections){requestedConnections=false;chat=true;connections.hidden=false;chatMode();refresh()}
 const card=document.createElement('div')
 card.className='ep-welcome'
 const title=document.createElement('strong'),detail=document.createElement('p')
 const empty=song.name==='Untitled'&&song.nativeProject
 title.textContent=song.demo?'Remix Night Ferry':empty?'Start with a sound':'Work on '+song.name
 detail.textContent=song.demo?'Press Space to play. Each planet is a track. Pick one, then switch to Mix to drag its level and pan.':
  empty?'Build a groove with a prompt, bring in audio, or draw your first notes in Classic.':
  'Select a planet, then try a suggestion. Double-click a region in Classic to edit it.'
 card.append(title,detail)
 function button(label,action,accent=false){
  const b=document.createElement('button')
  b.textContent=label;b.onclick=action
  if(accent)b.className='ep-primary'
  card.append(b)
  return b
 }
 if(empty)button('Make a beat',()=>send('Make a beat'),true)
 else{
  const b=button('',()=>el('play').click(),true)
  b.dataset.id='listen';updateWelcome()
 }
 button(empty?'Import audio':'New project',()=>call(empty?'importAudio':'startBlank'))
 log.append(card)
 updateWelcome()
 if(!song.demo&&!empty)respond('','Your edits are local. Connect AI for Claude or GPT.')
 const labels=song.demo?['Make a breakdown','Humanize hats','Undo']:
  empty?['Add a bassline','Add chords','Undo']:song.nativeProject?['Humanize selected','Repeat section','Undo']:['Solo selected','Lower selected 2 dB','Undo']
 const prompts=$('.ep-suggest')
 prompts.replaceChildren()
 for(const label of labels){
  const b=document.createElement('button')
  b.textContent=label;b.onclick=()=>send(label);prompts.append(b)
 }
}
function updateWelcome(){
 const listen=el('listen')
 if(listen) {
  if(listen.dataset.playing!==String(active)){
   listen.dataset.playing=String(active)
   listen.innerHTML=icon(active?'pause':'play',14)+(active?'Pause':'Play')
  }
  listen.disabled=!transportState.device
 }
 const f=transportState.focus
 if(!f)return
 const status=el('focusInfo')
 status.hidden=!f.active
 if(f.active) status.textContent=f.notes.length?f.notes.length+' notes selected':f.clips.length?
  f.clips.length+' region'+(f.clips.length===1?'':'s')+' selected':
  fixed(f.to-f.from)+' beats · '+(f.last-f.first+1)+' tracks selected'
}
async function suggest(action,target=selected(),capture=null){
 const r=await call('suggest',{action,trackId:target.id,focus:capture?.focus??transportState.focus.token},capture?.baseRevision??revision)
 return r?.pending?'Your variation is ready. Use Preview to compare, then Keep or Dismiss.':el('toast').textContent||'Try selecting a different passage.'
}
async function acceptAnswer(result,capture){
 if(!result || !result.answer)return 'No response from '+providerName(provider)+'.'
 if(!result.action&&result.level==null&&result.pan==null)return result.answer
 if(capture.session!==sid||capture.baseRevision!==revision||capture.trackId!==selected()?.id||(capture.focus!=null&&capture.focus!==transportState.focus.token))
  return 'Selection or mix changed. Ask again for a new proposal.'
 if(result.action)return suggest(result.action,selected(),capture)
 if(!Number.isFinite(result.level)||!Number.isFinite(result.pan))return 'The proposed mix was incomplete.'
 const reply=await call('propose',{trackId:capture.trackId,values:{level:result.level,pan:result.pan}},capture.baseRevision)
 return reply?.pending?result.answer+' Review the proposal before keeping it.':'No change made. Check the mix controls and pending proposal.'
}
async function send(s){
 if(asking){await port.postMessage({type:'chat.cancel'});return}
 if(connecting||!s.trim()||!sid||!selected())return
 el('prompt').value=''
 const session=sid
 const local=await wisdomChat(s)
 if(session!==sid)return
 if(local!==null){respond(s,local);return}
 wisdomSources=null
 if(!provider){
  const answer=await command(s)
  if(sid===session)respond(s,answer)
  return
 }
 const capture={session,baseRevision:revision,trackId:selected().id,focus:transportState.focus.token}
 connections.hidden=true;chatMode()
 asking=true;el('assistant').disabled=el('prompt').disabled=true
 el('run').textContent='■';el('run').setAttribute('aria-label','Cancel AI request')
 respond(s,'Waiting for '+providerName(provider)+'…')
 const waiting=$('.ep-convo').lastElementChild
 try{
  const answer=await acceptAnswer(await port.postMessage({...capture,type:'chat',text:s,provider}),capture)
  if(session===sid){waiting.remove();respond('',answer)}
 }catch{
  if(session===sid){waiting.remove();respond('','The conversation was interrupted.')}
 }finally{
  asking=false;el('assistant').disabled=el('prompt').disabled=false
  el('run').innerHTML=icon('send');el('run').setAttribute('aria-label','Send message')
 }
}
el('run').onclick=()=>send(el('prompt').value)
el('prompt').onkeydown=e=>{if(e.key==='Enter'&&!e.isComposing){e.preventDefault();send(el('prompt').value)}}
async function loopFrames(){
 await tick().catch(e=>{disconnected('Disconnected · '+e.message);window.webkit?.messageHandlers?.check?.postMessage('FAIL '+e.stack)})
 setTimeout(loopFrames,!sid?600:active||gesture?26:72)
}
loopFrames()
