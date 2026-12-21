// Assistant setup and in-app chat have independent permission boundaries.
const assistantPanel=wmNode(app,'dialog')
assistantPanel.id='assistants'
assistantPanel.setAttribute('aria-labelledby','assistants-heading')
const clients=[
 ['claude-desktop','Claude Desktop','Local MCP server','Quit Claude before setup, then reopen it. Ask “Use Easypants to mix this track.” Claude chooses when to use a tool.'],
 ['chatgpt','ChatGPT Desktop','Personal plug-in','Keep the app in Applications. Where available, import the ZIP with Plugins → Add ZIP file in ChatGPT on the web. Mention Easypants in a local desktop thread.'],
 ['claude-code','Claude Code','Default music skill','Adds music instructions to CLAUDE.md. Start a fresh conversation. Use /easypants to call the skill explicitly.'],
 ['codex','Codex','Default music skill','Adds music instructions to AGENTS.md. Start a fresh conversation. Use $easypants to call the skill explicitly.']
]
let assistantClient=clients[0][0],setupBusy=false,showSetup=false
window.addEventListener('easypants-assistants',()=>{if(sid)openAssistants();else showSetup=true})
el('outside').onclick=()=>openAssistants()
assistantPanel.onclose=()=>assistantPanel.replaceChildren()
function assistantStatus(text,problem=false){
 const status=assistantPanel.querySelector('[role=status]')
 if(status){
  status.textContent=text
  status.classList.toggle('wm-alarm',problem)
 }
}
async function openAssistants(action='status',key=assistantClient){
 if(!sid||setupBusy)return
 setupBusy=true
 const session=sid
 const request=action=>port.postMessage({type:'assistants',action,client:key,session})
 try{
  const answer=action==='status'?{}:await request(action)
  const info=await request('status')
  if(!info?.clients||session!==sid||action!=='status'&&!assistantPanel.open)return
  assistantClient=key
  const [id,name,type,details]=clients.find(c=>c[0]===key),item=info.clients[id]
  const dialog=assistantPanel
  dialog.replaceChildren()
  const head=wmNode(dialog,'div','','wm-row')
  const title=wmNode(head,'h2')
  title.id='assistants-heading'
  title.innerHTML=icon('orbit',26)+'Connect Assistants'
  const close=wmButton(head,'',()=>dialog.close())
  close.innerHTML=icon('close',16);close.setAttribute('aria-label','Close setup')
  wmNode(dialog,'p','Start a mix from chat, then open the same session in Easypants.')
  const access=wmNode(dialog,'div','','wm-group wm-row')
  const description=wmNode(access,'div')
  wmNode(description,'h3',info.enabled?'Local access is on':'Local access is off')
  wmNode(description,'small','Assistants can start Easypants in the background and work on the open project. Audio stays on this Mac.')
  wmButton(access,info.enabled?'Turn off':'Enable…',()=>openAssistants(info.enabled?'disable':'enable'),info.enabled?'':'wm-primary')
  const choices=wmNode(dialog,'nav')
  choices.setAttribute('aria-label','Choose a client')
  for(const [key,label] of clients){
   const button=wmButton(choices,label,()=>openAssistants('status',key))
   pressed(button,key===id)
  }
  const caption=wmNode(dialog,'div','','wm-row')
  wmNode(caption,'h3',name)
  wmNode(caption,'small',type,'ep-tag')
  wmNode(dialog,'p',details)
  if(item.error)wmNode(dialog,'p',item.error,'wm-alarm')
  if(item.manual&&!item.standard)wmNode(dialog,'small','The plug-in expects /Applications/Easypants.app. Move it there before trying ChatGPT.','wm-alarm')
  const actions=wmNode(dialog,'div','','wm-row wm-gap')
  if(item.manual){
   wmButton(actions,'Save plug-in ZIP…',()=>openAssistants('export'),'wm-primary').disabled=!item.available
  }else if(item.current)wmNode(actions,'strong','Configured','ep-set')
  else wmButton(actions,item.installed?'Update setup…':'Set up…',()=>openAssistants('install'),'wm-primary').disabled=!info.enabled||!!item.error
  wmButton(actions,'Test connection',()=>openAssistants('test')).disabled=!info.enabled
  if(item.installed)wmButton(actions,'Remove…',()=>openAssistants('remove'),'wm-delete')
  const status=wmNode(dialog,'div')
  status.setAttribute('role','status')
  wmNode(dialog,'small','Tests check the local app and settings. The client decides when to call tools. A provider may see track names, mix details and relevant preferences.')
  if(!dialog.open)dialog.showModal()
  if(answer.message||answer.error)assistantStatus(answer.error||answer.message,!!answer.error)
  if(action==='status'&&!showSetup&&choices.querySelector('[aria-pressed=true]'))choices.querySelector('[aria-pressed=true]').focus()
 }catch{
  assistantStatus('Local setup is unavailable. Reopen Connect Assistants to retry.',true)
 }finally{setupBusy=false}
}
