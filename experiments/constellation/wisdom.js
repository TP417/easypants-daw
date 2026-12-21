// Personal preferences belong to one native service. The page is a short-lived
// editor. Never cache preferences in localStorage or submit them as chat text.
const wisdomPanel=document.createElement('dialog')
wisdomPanel.id='wisdom'
wisdomPanel.setAttribute('aria-labelledby','wisdom-heading')
app.append(wisdomPanel)
const wisdomButton=el('wisdom')
wisdomButton.onclick=()=>openWisdom()
wisdomPanel.onclose=()=>wisdomPanel.replaceChildren()
window.addEventListener('easypants-wisdom',()=>openWisdom())
let wisdomPending=false,wisdomOpenSession='',wisdomPage='Preferences',wisdomSources=null
let memoryRevision=-1
const wisdomRequest=async input=>(await call('wisdom',{input}))?.wisdom
function updateWisdom(f){
 if(!wisdomButton)return
 if(showSetup&&sid){showSetup=false;openAssistants()}
 if(memoryRevision!==f.wisdomEpoch){memoryRevision=f.wisdomEpoch;wisdomSources=null}
 const state=f.privateSession?'Private session':'On this Mac'
 if(wisdomButton.lastElementChild.textContent!==state){
  wisdomButton.lastElementChild.textContent=state
  pressed(wisdomButton,!!f.privateSession)
  wisdomSources=null
 }
 if(wisdomOpenSession!==sid){
  wisdomSources=null
  wisdomOpenSession=sid
  if(wisdomPanel.open)wisdomPanel.close()
 }
 if(wisdomPending&&sid){wisdomPending=false;openWisdom()}
}
function wmNode(parent,tag,text='',cls=''){
 const node=document.createElement(tag)
 if(cls)node.className=cls
 if(text)node.textContent=text
 parent.append(node)
 return node
}
function wmButton(parent,title,action,cls=''){
 const button=wmNode(parent,'button',title,cls)
 button.type='button'
 button.onclick=async()=>{
  if(button.disabled)return
  button.disabled=true
  try{await action(button)}catch{wmNotice('Something interrupted that action. Your music is unchanged.')}
  finally{button.disabled=false}
 }
 return button
}
function wmNotice(text){
 const target=wisdomPanel.querySelector('[role=status]')
 if(target)target.textContent=text
}
function wmMenu(parent,label,items,first,value=''){
 const selection=wmNode(wmNode(parent,'label',label),'select')
 if(first)selection.add(new Option(first,''))
 for(const item of items){
  if(Array.isArray(item))selection.add(new Option(item[1],item[0]))
  else selection.add(new Option(item[0].toUpperCase()+item.slice(1),item))
 }
 selection.value=value
 return selection
}
function wmInput(parent,label,value,example){
 const input=wmNode(wmNode(parent,'label',label),'input')
 input.value=value||'';input.placeholder=example;input.maxLength=240
 input.autocomplete='off'
 return input
}
function wmToggle(parent,label,on,action){
 const container=wmNode(parent,'label','','wm-toggle')
 const input=wmNode(container,'input')
 input.type='checkbox';input.checked=on
 if(action)input.onchange=()=>action(input.checked)
 container.append(label)
 return input
}
function wmRows(parent,rows,relevant=false){
 for(const item of rows){
  const row=wmNode(parent,'div','','wm-line')
  wmNode(row,'strong',item.body)
  wmNode(row,'small',item.why)
  if(relevant)continue
  const opts=wmNode(row,'div','','wm-row')
  if(item.status==='tentative')wmButton(opts,'Confirm',()=>wmApply({op:'confirm',lesson:item.id,event:crypto.randomUUID()},'Preference confirmed'),'wm-primary')
  wmButton(opts,'Correct',()=>openWisdom('Preferences','',item))
  wmButton(opts,item.pin?'Unpin':'Pin',()=>wmApply({op:'pin',lesson:item.id},item.pin?'Unpinned':'Pinned'))
  if(item.edits)wmButton(opts,'Undo revision',()=>wmApply({op:'revert',lesson:item.id},'Previous version restored'))
  wmButton(opts,'Evidence',()=>openWisdom('Evidence','',null,item.id))
  wmButton(opts,'Forget',button=>{
   button.remove()
   wmButton(opts,'Cancel',()=>openWisdom())
   wmButton(opts,'Forget this lesson and evidence',()=>wmApply({op:'forget',lesson:item.id},'Lesson and linked evidence forgotten'),'wm-delete').focus()
  },'wm-delete')
 }
}
async function wmApply(input,message,page=wisdomPage){
 const output=await call('wisdom',{input})
 if(!output){wmNotice(el('toast').textContent||'Couldn’t update Wisdom.');return}
 wisdomSources=null
 await openWisdom(page,message)
}
async function openWisdom(page='Preferences',message='',edit=null,lesson='',offset=0){
 if(!sid){wisdomPending=true;return}
 const current=sid
 const response=await call('wisdom',{input:{op:'list',offset}})
 if(!response||current!==sid)return
 const data=response.wisdom, prefs=data.settings||{}
 wisdomPage=page;wisdomOpenSession=current
 const box=wisdomPanel
 box.replaceChildren()
 const heading=wmNode(box,'div','','wm-row')
 const title=wmNode(heading,'h2')
 title.id='wisdom-heading';title.innerHTML=icon('orbit',26)+'Wisdom'
 wmToggle(heading,'Private session',data.private,on=>wmApply({op:'private',on},on?'Personal memory paused':'Personal memory resumed','Preferences'))
 const close=wmButton(heading,'',()=>box.close())
 close.innerHTML=icon('close',16);close.setAttribute('aria-label','Close Wisdom')
 const show=()=>{
  wmNode(box,'div',message||data.warning||'').setAttribute('role','status')
  if(!box.open)box.showModal()
  if(!message)box.scrollTop=0
 }
 if(data.private||data.available===false){
  wmNode(box,'p',data.private?'Personal memory is paused for this session. No preferences will be recalled or learned. You can keep working and saving your music.':'Wisdom is unavailable for this session.','wm-gap')
  show();return
 }
 const nav=wmNode(box,'nav')
 for(const name of ['Preferences','Project','Evidence','Backups']){
  const b=wmButton(nav,name,()=>openWisdom(name))
  pressed(b,name===page)
 }
 if(page==='Preferences'){
  const compose=wmNode(box,'div','','wm-group')
  const note=wmInput(compose,edit?'Correct this preference':'What should I remember?',edit?.body,'Leave space around the groove at drops')
  const when=wmNode(compose,'div','','wm-row wm-gap')
  const scope=wmMenu(when,'Apply to',[['matching','Matching music'],['project','Only for this project'],['track','Only this track'],['all','All my music']],null,edit?.scope||'matching')
  const role=wmMenu(when,'Part',[['auto','Detect part'],['','Any part'],...data.roles],null,edit?.role??'auto')
  const section=wmMenu(when,'Section',[['auto','Detect section'],['','Any section'],...data.parts],null,edit?.part??'auto')
  const style=wmNode(compose,'div','','wm-row wm-gap')
  const detect=value=>value?'Detect or use '+value:'Detect from note'
  const genre=wmMenu(style,'Genre',[['auto',detect(prefs.genre)],['','Any genre'],...data.genres],null,edit?.genre??'auto')
  const voice=wmMenu(style,'Vocals',[['auto',detect(prefs.voice)],['','Either'],'vocal','instrumental'],null,edit?.voice??'auto')
  scope.onchange=()=>{
    style.hidden=scope.value!=='matching'
    role.parentElement.hidden=scope.value==='track'
    section.parentElement.hidden=scope.value==='all'
  }
  scope.onchange()
  const buttons=wmNode(compose,'div','','wm-row wm-gap')
  const save=wmButton(buttons,edit?'Save correction':'Remember',async()=>{
   if(!note.value.trim()){note.focus();return}
   await wmApply({op:edit?'correct':'remember',body:note.value,lesson:edit?.id||'',scope:scope.value,
    ...(role.value==='auto'?{}:{role:role.value}),...(section.value==='auto'?{}:{part:section.value}),
    ...(genre.value==='auto'?{}:{genre:genre.value}),...(voice.value==='auto'?{}:{voice:voice.value}),event:crypto.randomUUID()},
    edit?'Preference corrected':'Remembered on this Mac')
  },'wm-primary')
  note.onkeydown=e=>{if(e.key==='Enter'&&!e.isComposing)save.click()}
  if(edit)wmButton(buttons,'Cancel',()=>openWisdom())
  wmNode(buttons,'small',prefs.isolated?'Isolated project · preferences stay here':'Keep client names and file paths out of preferences.')
  wmNode(box,'h3',data.lessons.length?'Your preferences':'How Wisdom works','wm-gap')
  if(!data.lessons.length)wmNode(box,'p','Your instructions apply immediately. Patterns across three independent projects can become tentative suggestions. You decide what to keep.')
  else wmRows(wmNode(box,'div','','wm-list'),data.lessons)
  if(offset||data.more){
   const pager=wmNode(box,'div','','wm-row wm-gap')
   if(offset)wmButton(pager,'Previous',()=>openWisdom(page,'',null,'',Math.max(0,offset-32)))
   wmNode(pager,'small','Page '+(1+Math.floor(offset/32)))
   if(data.more)wmButton(pager,'Next',()=>openWisdom(page,'',null,'',offset+data.lessons.length))
  }
  show()
  if(edit)note.focus()
  return
 }
 if(page==='Project'){
  wmNode(box,'h3',song.name)
  wmNode(box,'p','Current instructions come first. The project brief comes next, ahead of your other preferences.')
  const fields=wmNode(box,'div','','wm-group')
  const brief=wmInput(fields,'Private project brief',prefs.brief,'Let the rhythm lead. Keep the vocal dry.')
  const row=wmNode(fields,'div','','wm-row wm-gap')
  const genre=wmMenu(row,'Genre',data.genres,'Unspecified',prefs.genre)
  const voice=wmMenu(row,'Vocals',['vocal','instrumental'],'Unspecified',prefs.voice)
  const opts=wmNode(fields,'div','','wm-row wm-gap')
  const isolated=wmToggle(opts,'Isolate this project from other music',prefs.isolated)
  wmButton(opts,'Save context',()=>wmApply({op:'settings',genre:genre.value,voice:voice.value,brief:brief.value,isolated:isolated.checked},'Project context saved'),'wm-primary')
  wmNode(box,'h3','Project summary','wm-gap')
  const summary=data.summary
  wmNode(box,'p',summary.updated?[summary.worked+' kept',summary.rejected+' rejected or undone',summary.unresolved+' unresolved'].join('  ·  '):'No reflection yet. Wisdom updates after a quiet moment.')
  if(summary.details?.length){
   const recent=wmNode(box,'div','','wm-group')
   const labels={manual:'Edited',keep:'Kept',dismiss:'Dismissed',reject:'Rejected',propose:'Pending',remember:'Remembered',correct:'Corrected',confirm:'Confirmed'}
   for(const event of summary.details){
    const action=event.active?labels[event.kind]:'Undone'
    const unit={level:' dB',pan:'%',velocity:' velocity'}[event.topic]
    const amount=unit&&event.amount?(event.amount>0?'+':'')+Math.round(event.amount*10)/10+unit:''
    wmNode(recent,'small',[action,event.role,event.part,event.topic==='velocity'&&amount?'':event.topic,amount].filter(Boolean).join('  ·  '))
   }
  }
  wmButton(box,'Finish Project',()=>wmApply({op:'finish',event:crypto.randomUUID()},'Summary updated. You can keep editing.'),'wm-gap')
 }
 if(page==='Evidence'){
  const why=wmNode(box,'div','','wm-group')
  wmNode(why,'h3','Why this suggestion?')
  const source=wisdomSources||data.recall
  if(source.brief)wmNode(why,'p',source.brief)
  if(!source.lessons.length)wmNode(why,'p','No personal preferences matched. Suggestions use the current request and project context.')
  wmRows(why,source.lessons,true)
  const search=wmNode(box,'div','','wm-row wm-gap')
  const text=wmInput(search,'Search recent evidence',null,'Bass, level, dismiss, undo…')
  const result=wmNode(box,'div','','wm-list')
  async function query(key){
   const answer=await wisdomRequest({op:'evidence',query:text.value,lesson:key||''})
   result.replaceChildren()
   for(const event of answer?.evidence||[]){
    const row=wmNode(result,'div','','wm-line')
    const amount=event.amount?Math.round(event.amount*100)/100+(event.topic==='level'?' dB':event.topic==='pan'?'%':''):''
    wmNode(row,'strong',[event.kind,event.role,event.topic,amount].filter(Boolean).join('  ·  '))
    wmNode(row,'small',[event.here?'This project':'Another project',event.source,event.genre,event.voice,event.part,event.status,new Date(event.stamp*1000).toLocaleDateString()].filter(Boolean).join('  ·  '))
   }
   if(!result.children.length)wmNode(result,'p','No matching edits yet.','wm-gap')
  }
  const action=wmButton(search,'Search',()=>query())
  text.onkeydown=e=>{if(e.key==='Enter')action.click()}
  await query(lesson)
 }
 if(page==='Backups'){
  const act=(parent,name,action,done,cls='')=>wmButton(parent,name,async()=>{
   const result=await port.postMessage({type:'wisdom.file',action,session:sid})
   if(result.error)wmNotice(result.error)
   if(result.ok){wisdomSources=null;await openWisdom(page,done)}
  },cls)
  wmNode(box,'h3','Take your sound with you')
  wmNode(box,'p','Backups are encrypted. Keep the recovery phrase somewhere safe. Without it, your backup can’t be opened.')
  const main=wmNode(box,'div','','wm-row')
  act(main,'Back up Wisdom','backup','Backup verified and revealed in Finder.','wm-primary')
  act(main,'Restore Wisdom','restore','Restored. Your previous Wisdom backup is selected in Finder.')
  wmNode(box,'h3','Automatic backups','wm-line')
  wmNode(box,'p','Choose a folder, including a synced folder if you like. Wisdom stays on this Mac. When it changes, a new encrypted file is made at most once a day while you work. Keep an eye on space in that folder.')
  const auto=wmNode(box,'div','','wm-row')
  act(auto,data.automatic?'Change folder or phrase':'Choose a folder','automatic','Automatic backups enabled.')
  if(data.automatic){
   act(auto,'Back up now','backupNow','Backup verified and revealed in Finder.')
   act(auto,'Turn off','stopAutomatic','Automatic backups disabled. Existing files remain.')
  }
  wmNode(box,'h3','Readable profile','wm-line')
  wmNode(box,'p','Export your lessons as plain Markdown and JSON. These files are unencrypted and can contain personal details.')
  act(box,'Export readable profile','export','Private profile revealed in Finder.')
 }
 show()
}
async function wisdomChat(text){
 const q=text.trim()
 const remember=q.match(/^(remember|only for (?:this|the) project)[,: ]+(.+)/i)
 if(remember){
  const scoped=/^only/i.test(remember[1])
  const response=await wisdomRequest({op:'remember',body:remember[2].trim(),scope:scoped?'project':'matching',event:crypto.randomUUID()})
  return response?.ok?(scoped?'I’ll use that only for this project.':'Remembered for matching music. Open Wisdom to narrow or correct it.'):'Couldn’t save that preference. Check Wisdom and private mode.'
 }
 if(/^(wisdom|what do you remember|show (?:my )?preferences)\??$/i.test(q)){
  await openWisdom()
  return 'Your personal preferences are in Wisdom.'
 }
 if(/^(why( this suggestion)?|show evidence)\??$/i.test(q)){
  await openWisdom('Evidence')
  return 'Wisdom shows the matching preferences and their sources.'
 }
 if(/^(?:i want to )?(?:mix this track|mix this|help me mix(?: this track)?|suggest a mix|balance selected)[.!]?$/i.test(q)&&!provider){
  const track=selected()
  const result=await call('balance',{trackId:track.id})
  if(!result)return el('toast').textContent||'Choose a track with active audio.'
  wisdomSources=result.context
  const hint={ask:' Have a favourite effect? Name it in AI chat or ask for Apple only.',
              apple:' AI chat can use Apple’s built-in effects as a starting point.'}
  return result.reason+(hint[result.effects?.default]||'')
 }
 return null
}
