function rng(seed){return ()=>{seed=(1664525*seed+1013904223)>>>0;return seed/4294967296}}
function dot(c,x,y,r,col){c.fillStyle=col;c.beginPath();c.arc(x,y,r,0,TAU);c.fill()}
function glow(c,x,y,r,col,k=1){const gr=c.createRadialGradient(x,y,0,x,y,r);gr.addColorStop(0,col);gr.addColorStop(.28,col+"7a");gr.addColorStop(1,col+"00");c.save();c.globalAlpha=k;c.fillStyle=gr;c.fillRect(x-r,y-r,2*r,2*r);c.restore()}
function streak(g,x,y,r,a=1){
 g.save();g.translate(x,y);g.globalAlpha=a
 for(let i=0;i<2;i++){g.scale(1,i===0?.048:.10);glow(g,0,0,i?r*.4:r,"#94eeff",a);g.scale(1,i===0?1/.048:10);g.rotate(Math.PI/2)}
 g.restore()
}
function ellipse(c,x,y,r,h,rot,col,width=1){
 c.strokeStyle=col;c.lineWidth=width;c.beginPath();c.ellipse(x,y,r,h,rot,0,TAU);c.stroke()
}
let back,bw,bh,clock=0
function universe(w,h){
 back=document.createElement("canvas");back.width=w*2;back.height=h*2;bw=w;bh=h
 const g=back.getContext("2d"),random=rng(416);g.scale(2,2)
 const spread=()=>random()+random()+random()+random()-2
 g.fillStyle="#020a1c";g.fillRect(0,0,w,h);g.globalCompositeOperation="lighter"
 glow(g,w*.48,h*.46,w*.59,"#042969",.72);glow(g,w*.89,h*.09,w*.45,"#03123b",.65)
 glow(g,w*.05,h*.92,w*.36,"#34165b",.45)
 const centerX=w*.5,centerY=h*.465,R=Math.min(w*.44,h*.87)
 g.save();g.translate(centerX,centerY);g.rotate(w<520?-.83:-.31)
 for(let i=0;i<970;i++){
 let r=random()**.72,ang=(i%3)*TAU/3-3.6*r+spread()*.37
 let x=cos(ang)*r*R*1.55, y=sin(ang)*r*R*.44+spread()*R*.08
 glow(g,x,y,(.035+random()*.29)*R,random()>.6?"#155afe":"#5013d6",.012+random()*.033)
 }
 for(let i=0;i<opts.density*245;i++){
 const r=random()**.62,t=(i%3)*TAU/3-3.6*r+spread()*.39
 let x=cos(t)*r*R*1.55, y=sin(t)*r*R*.44+spread()*R*.088
 g.fillStyle=i%4?"#379bff":"#bfdcff";g.globalAlpha=.021+random()**4*.5
 let z=.28+random()**4*1.04;g.fillRect(x,y,z,z)
 }
 g.restore()
 for(let i=0;i<w*h/200*opts.density/80;i++){
 let x=random()*w,y=random()*h,p=random()**9
 g.globalAlpha=.12+random()*.68;g.fillStyle=i%5?"#73b6ff":"#ecfbff"
 let size=.28+p*1.14;g.fillRect(x,y,size,size)
 if(p>.89&&i%3===0){glow(g,x,y,5+random()*8,"#2875fc",.4);dot(g,x,y,1,"#b1faff");if(i%4===0)streak(g,x,y,8+random()*11,.8)}
 }
 g.globalAlpha=1
 for(let j=0;j<18;j++){
 let x=random()*w,y=random()*h
 for(let k=0;k<18;k++){
 const u=x+spread()*w*.06,v=y+spread()*h*.15
 g.beginPath();g.moveTo(x,y);g.lineTo(u,v);g.lineWidth=.65;g.strokeStyle="#3986d63a";g.stroke()
 dot(g,u,v,.5+random()*.75,"#5abfff88");if(k%3){x=u;y=v}
 }}
}
function body(g,x,y,r,f,i,selected,pulse){
 const large=i===0,a=large?.22:.33,hue=tracks[i].color
 g.save();g.translate(x,y);g.globalCompositeOperation="lighter"
 glow(g,0,0,r*(3.8+pulse*.9),hue,.24+pulse*.21)
 glow(g,0,0,r*1.7,hue,.33)
 if(selected||large){
 for(let m=0;m<4;m++)ellipse(g,0,0,r*(1.25+m*.12),r*(1.25+m*.12),0,m===0&&selected?hue+"ab":hue+"3a",.8)
 for(let j=0;j<80;j++){
 let ang=j*TAU/80+f*.035,rad=r*1.45
 g.beginPath();g.moveTo(rad*cos(ang),rad*sin(ang));rad+=j%5?1.6:4;g.lineTo(rad*cos(ang),rad*sin(ang));g.strokeStyle=hue+"8f";g.lineWidth=.68;g.stroke()}
 }
 g.globalCompositeOperation="source-over"
 let bg=g.createRadialGradient(-r*.33,-r*.48,0,0,0,r)
 bg.addColorStop(0,"#1853ae");bg.addColorStop(.57,"#05286c");bg.addColorStop(.88,"#0a4789");bg.addColorStop(1,hue)
 dot(g,0,0,r,bg);dot(g,0,0,r,hue+"3e");g.globalCompositeOperation="lighter"
 const rand=rng(50+i)
 const n=large?2050:320
 for(let j=0;j<n;j++){
 let t=j*2.39996,lat=Math.acos(1-2*(j+.5)/n),lon=t+f*(.21+i*.026)
 let u=cos(lon)*sin(lat),v=cos(lat),d=sin(lon)*sin(lat)
 let s=r*(1+.043*sin(v*13+f*.78)*sin(lon*4+v*9)+pulse*.06)
 let xx=s*(u*.91+v*.414),yy=s*(v*.91-u*.414)
 g.globalAlpha=.13+(d+1)*.28+rand()*.18
 g.fillStyle=j%4?hue:"#c7e8ff"
 let z=(large?.44:.39)+rand()*.74
 g.fillRect(xx,yy,z,z)
 }
 g.globalAlpha=1
 for(let j=0;j<(large?10:4);j++){
 const phi=j*.82+.25*sin(f*.23+j)
 ellipse(g,0,0,r*(1.01+sin(j+f*.17)*.08),r*(.7+.26*sin(j+f*.24)),phi,hue+"64",.6)
 }
 for(let j=0;j<(large?14:4);j++){
 const extent=r*(1.58+j*.047)
 ellipse(g,0,0,extent,extent*(a+.04*sin(j+f*.41)),-.27+.04*cos(f*.18+j*.12),hue+"55",.62)
 }
 for(let j=0;j<(large?1150:95);j++){
 const t=rand()*TAU+f*.26,z=r*(1.3+rand()*.93),u=z*cos(t),v=z*(a+(rand()-.5)*.16)*sin(t)
 g.globalAlpha=rand()*.83
 g.fillStyle=j%3?hue:"#c2f4ff";g.fillRect(u*.96+v*.28,v*.96-u*.28,.35+rand(),.4+rand()*.68)
 }
 g.globalAlpha=1
 glow(g,-r*.65,-r*.73,r*.95,hue,.64);glow(g,r*.81,r*.42,r*.72,hue,.65)
 if(large||selected){streak(g,-r*.66,-r*.72,r*1.12,.92);glow(g,-r*.66,-r*.72,r*.39,"#84efff",.8)}
 if(pulse>.06)ellipse(g,0,0,r*(1.3+(1-pulse)*1.1),r*(1.3+(1-pulse)*1.1),0,"rgba(101,225,255,"+pulse*.72+")",1)
 g.restore()
}

const cam={yaw:0,pitch:0,zoom:1}
let planets=[],centers=[],focusSlide=null
function defaultPlanet(i,w){
 const extra=[[.42,.21,-.36],[.85,.65,.22],[.38,.77,.26],[.1,.57,-.22]]
 const desktop=[[.485,.45,0],[.177,.4,.24],[.645,.187,-.28],[.823,.394,.24],[.665,.702,-.19],[.278,.674,.19]]
 const phone=[[.48,.445,0],[.16,.288,.15],[.717,.196,-.3],[.837,.568,.25],[.59,.715,-.2],[.175,.623,.15]]
 if(i>=10){
  const a=i*2.39996,r=.26+.17*((i*7)%11)/10
  return [cos(a)*r,sin(a)*r*.8,sin(i)*.38]
 }
 const wide=[[.50,.46,0],[.175,.38,.24],[.38,.19,-.19],[.66,.20,-.2],[.82,.42,.27],
  [.68,.68,.18],[.46,.76,-.32],[.22,.64,-.17],[.32,.48,.33],[.56,.27,-.4]]
 const [x,y,d]=(native&&tracks.length>6&&w>=530?wide:(w<530?phone:desktop).concat(extra))[i]
 return [x-.5,y-.46,d]
}
function frameRotate(x,y,z,cam){
 const a=cam.yaw,b=cam.pitch,k=z*cos(a)+x*sin(a)
 return [x*cos(a)-z*sin(a),y*cos(b)-k*sin(b),k*cos(b)+y*sin(b)]
}
function galaxyPivot(w,now=performance.now()){
 // A planet being dragged must move under the cursor without moving the camera.
 if(drag?.type==='planet')return drag.pivot
 const target=selected().pos||defaultPlanet(focus,w)
 if(!focusSlide)return target
 const t=clamp((now-focusSlide.start)/320)
 if(t>=1||!opts.motion||focusSlide.track!==selected()){
  focusSlide=null
  return target
 }
 const ease=t*t*(3-2*t)
 return target.map((v,i)=>lerp(focusSlide.from[i],v,ease))
}
function centrePlanet(from){
 focusSlide=opts.motion&&mode==='galaxy'?{from,track:selected(),start:performance.now()}:null
 dirty=true
}
function worldPosition(x,y,d,w,h,pivot){
 const u=(x/w-.5)/cam.zoom,v=(y/h-.5)/cam.zoom
 const a=cam.yaw,b=cam.pitch,k=d*cos(b)-v*sin(b)
 return [pivot[0]+u*cos(a)+k*sin(a),pivot[1]+v*cos(b)+d*sin(b),pivot[2]+k*cos(a)-u*sin(a)]
}
// Use the exact loop buffer, including silent lead-ins and clip moves. Average
// power across channels so a wide stereo source cannot cancel itself visually.
function planetLevel(buffer,f,trim){
 const end=Math.min(buffer.length,Math.floor(f*buffer.length)+1)
 const start=Math.max(0,end-Math.round(buffer.sampleRate*.045))
 let energy=0
 for(let c=0;c<buffer.numberOfChannels;c++){
  const data=buffer.getChannelData(c)
  for(let j=start;j<end;j++)energy+=data[j]*data[j]
 }
 const power=energy/((end-start)*buffer.numberOfChannels)
 return clamp((10*Math.log10(Math.max(power,1e-10))+trim+60)/56)
}
function updateRadii(f,delta){
 for(const t of tracks){
  const buffer=active&&opts.motion&&(native||t.voice?.s.buffer)
  const on=audible(t)
  const target=on&&buffer?(native?clamp((20*Math.log10(Math.max(t.rms,1e-5))+60)/56):planetLevel(buffer,f,t.level)):0
  const prior=t.energy??target
  const ease=1-Math.exp(-delta/(target>prior?22:125))
  t.energy=buffer&&on?lerp(prior,target,ease):0
  // Keep the original composition at rest while making trim gestures visible.
  t.size=!on ? .48 : buffer ? .48+1.10*t.energy : clamp(1+t.level*.022,.5,1.25)
 }
}
function layoutSky(w,h){
 const pivot=galaxyPivot(w)
 return tracks.map((t,i)=>{
  const p=t.pos||defaultPlanet(i,w)
  const [u,v,z]=frameRotate(p[0]-pivot[0],p[1]-pivot[1],p[2]-pivot[2],cam)
  const x=w*(.5+u*cam.zoom),y=h*(.5+v*cam.zoom)
  const scale=clamp(Math.min(w/820,h/460),.67,1.28)*Math.sqrt(cam.zoom)
  const r=([43,19,15,16,18,17,13,13,12,13][i]??12)*scale*clamp(1+z*.38,.6,1.4)
  return [x,y,r*(t.size??1),z,r]
 })
}
function pathPoint(a,b,bend,p){
 const dx=b[0]-a[0],dy=b[1]-a[1],q=2*p*(1-p)*bend
 return [a[0]+p*dx-q*dy,a[1]+p*dy+q*dx]
}
function route(g,a,b,i,j,k,beat){
 const hue=tracks[j].color,from=tracks[i].color,near=focus===i||focus===j
 const dx=b[0]-a[0],dy=b[1]-a[1],bend=[-.19,.19,-.17,.15,.22][k%5]
 const beam=g.createLinearGradient(a[0],a[1],b[0],b[1])
 beam.addColorStop(0,from);beam.addColorStop(.47,'#2687ff');beam.addColorStop(1,hue)
 const rand=rng(433+k)
 function wire(curve,alpha,width){
  g.beginPath();g.moveTo(a[0],a[1]);g.quadraticCurveTo((a[0]+b[0])/2-dy*curve,(a[1]+b[1])/2+dx*curve,b[0],b[1])
  g.lineWidth=width;g.strokeStyle=beam;g.globalAlpha=alpha;g.stroke()
 }
 g.save();g.globalCompositeOperation='lighter'
 wire(bend,near?.16:.055,6);wire(bend,near?.9:.39,near?1.15:.68)
 for(let m=0;m<(near?14:7);m++)wire(bend+(rand()-.5)*.26+.025*sin(clock*.6+m),near?.17:.098,.56)
 for(let m=0;m<Math.min(500,hypot(dx,dy));m++){
  const [x,y]=pathPoint(a,b,bend+(rand()-.5)*.32,(rand()+clock*.019)%1)
  g.globalAlpha=rand()*(near?.84:.43);g.fillStyle=m%2?hue:'#64bcff';g.fillRect(x,y,rand()+.31,.8)
 }
 g.globalAlpha=1
 const signal=active&&opts.motion&&audible(tracks[j])?peak(tracks[j],beat):0
 for(let m=0;m<(near?5:2);m++){
  const p=(clock*(.063+.01*(j%3))+m*.2+k*.34)%1,[x,y]=pathPoint(a,b,bend,p),r=(m===0&&near?2.5:1.3)+signal*1.6
  glow(g,x,y,6*r,m%2?hue:'#2787ff',.66);glow(g,x,y,r*2,hue);dot(g,x,y,r*.65,'#efffff')
  if(!m)streak(g,x,y,17,.65)
 }
 g.restore()
}
function sky(g,w,h,beat){
 centers=layoutSky(w,h)
 const pairs=[[0,1],[0,2],[0,3],[0,4],[0,5],[1,5],[2,3],[2,1],[3,4],[5,4],[2,5],[1,3],[2,4]]
 for(let j=6;j<tracks.length;j++)pairs.push([0,j],[j-5,j])
 pairs.forEach(([a,b],k)=>centers[a]&&centers[b]&&route(g,centers[a],centers[b],a,b,k,beat))
 const order=tracks.map((_,i)=>i).filter(i=>i!==focus).sort((a,b)=>centers[a][3]-centers[b][3])
 order.push(focus)
 for(const i of order){
  const t=tracks[i],[x,y,r,z,rest]=centers[i],b=planets[i]
  body(g,x,y,r,clock,i,focus===i,t.energy??0)
  if(t.kind==='audio'){
   g.save();g.translate(x,y);g.rotate(-.23);g.fillStyle='#edffff';g.shadowBlur=5;g.shadowColor=t.color
   const peaks=clip(t).peaks
   for(let m=-16;m<=16;m++){
    const a=peaks[Math.floor((m+16)/33*peaks.length)]*.009*r
    g.fillRect(m*r*.088,-a/2,1.1,Math.max(1,a))
   }
   g.restore()
  }
  if(!audible(t)){dot(g,x,y,r*1.1,'#041124cd');g.fillStyle='#cad6ea';g.font='bold 12px sans-serif';g.textAlign='center';g.fillText(native&&!t.mute?'–':'M',x,y+4)}
  b.hidden=false;b.style.left=x+'px';b.style.top=y+'px'
  // Reserve room for the loudest attacks so labels and clicks stay put.
  const bound=rest*(active&&opts.motion ? 1.58 : Math.max(1,t.size??1))
  b.style.setProperty('--r',Math.max(rest*(i===0?1.38:1.16),bound*1.1)+'px')
  b.style.setProperty('--hit',Math.max(46,2*bound,2.4*rest)+'px')
  b.style.zIndex=String(i===focus?100:Math.round(40+z*30))
  b.firstChild.hidden=!opts.names
 }
 if(drag?.type==='planet'&&action==='mix'){
  const t=tracks[drag.i],[x,y,r]=centers[drag.i]
  g.save();g.strokeStyle=t.color+'88';g.setLineDash([3,5])
  g.beginPath();g.moveTo(x,50);g.lineTo(x,h-60);g.moveTo(0,y);g.lineTo(w,y);g.stroke()
  g.fillStyle='#07152bf5';g.beginPath();const tx=clamp(x,74,w-74),ty=clamp(y-r-43,51,h-66)
  g.roundRect(tx-70,ty-13,140,26,13);g.fill();g.fillStyle='#ebf6ff';g.font='12px Menlo,monospace';g.textAlign='center'
  g.fillText(panText(t)+' · '+levelText(t),tx,ty+4);g.restore()
 }
}
function paintStars(g,w,h){
 if(!back||bw!==w||bh!==h)universe(w,h)
 g.drawImage(back,0,0,w,h)
 const random=rng(477),az=mode==='galaxy'?cam.yaw:camera.yaw
 g.save();g.globalCompositeOperation='lighter'
 for(let i=0;i<opts.density*2.4;i++){
  const t=random()*TAU+clock*.036-az*(i%5)*.09,d=.195+random()*.32
  const x=w*(.5+d*cos(t)),y=h*(.47+d*.82*sin(t))-(x-w*.5)*.15
  if(i%10===0)glow(g,x,y,8,'#2682ff',.63)
  dot(g,x,y,.5+random(),i%3?'#acdbffaf':'#b288ff85')
 }
 g.restore()
}
