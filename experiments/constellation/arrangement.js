const camera={yaw:-.38,pitch:.83,zoom:1,x:0,y:0}
const order=()=>native?tracks.map((t,i)=>i).sort((a,b)=>tracks[a].index-tracks[b].index):[1,0,...tracks.slice(2).map((_,k)=>k+2)]
let transition=null,metric=null
function cameraFor(w,h){
 const flat=mode==='flat',n=tracks.length
 const x0=w<500?82:native?136:104,top=80,bottom=h-72
 const scale=Math.min((w-(w<490?53:83))/12.2,(h-135)/8.1)*camera.zoom
 const mx=w*.52+camera.x*w,my=h*.51+camera.y*h
 const a=camera.yaw,b=camera.pitch,ca=cos(a),sa=sin(a),cb=cos(b),sb=sin(b)
 const dz=6/n*(w<455?1.32:1)
 function project(beat,row,elevation=0){
  if(flat)return [x0+beat/32*(w-x0-15),top+(row+.5)*(bottom-top)/n-elevation*(bottom-top)/n,1]
  const x=(beat/32-.5)*10,z=(row+.5-n/2)*dz
  const u=x*ca-z*sa,k=x*sa+z*ca
  const d=k*cb+elevation*sb,p=19/(19-d)
  return [mx+u*scale*p,my+(k*sb-elevation*cb)*scale*p,p]
 }
 function unproject(x,y){
  if(flat)return [32*(x-x0)/(w-x0-15),(y-top)*n/(bottom-top)-.5]
  const v=(y-my)/scale,k=19*v/(19*sb+v*cb),u=(x-mx)/scale*(19-k*cb)/19
  return [((u*ca+k*sa)/10+.5)*32,(k*ca-u*sa)/dz+n/2-.5]
 }
 return {project,unproject,flat,n,x0,top,bottom,dz}
}
function poly(g,pts,fill,stroke,width=.7){
 g.beginPath();pts.forEach(([x,y],i)=>i?g.lineTo(x,y):g.moveTo(x,y));g.closePath()
 if(fill){g.fillStyle=fill;g.fill()}if(stroke){g.lineWidth=width;g.strokeStyle=stroke;g.stroke()}
}
function line(g,a,b,c,width=1){
 g.beginPath();g.moveTo(a[0],a[1]);g.lineTo(b[0],b[1]);g.strokeStyle=c;g.lineWidth=width;g.stroke()
}
function noteBox(g,P,b,e,k,l,height,color,hot){
 const foot=[P(b,k),P(e,k),P(e,l),P(b,l)]
 const lid=[P(b,k,height),P(e,k,height),P(e,l,height),P(b,l,height)]
 poly(g,foot,color+'65')
 for(let j=0;j<4;j++){
  const next=(j+1)%4
  if(foot[j][0]<foot[next][0])continue
  poly(g,[foot[j],foot[next],lid[next],lid[j]],color+(j%2?'8e':'b7'),color+'c0',.4)
 }
 poly(g,lid,hot?'#f7ffff':color,hot?'#fff':'#dffaff75',.58)
 if(hot)glow(g,lid[0][0],lid[0][1],14,color,.56)
}
function tag(g,text,x,y,color,sel,w){
 g.save();g.font=(sel?'600 ':'500 ')+'11px -apple-system,Helvetica,sans-serif'
 let name=text
 const maxWidth=native?95:77
 if(g.measureText(name).width>maxWidth){
  while(name.length&&g.measureText(name+'…').width>maxWidth)name=name.slice(0,-1)
  name+='…'
 }
 const tw=g.measureText(name).width+17
 const px=clamp(x,5,w-tw-4)
 g.fillStyle=sel?'#0c233cfa':'#061429e8';g.strokeStyle=sel?color:color+'77';g.lineWidth=.9
 g.beginPath();g.roundRect(px,y-10,tw,20,6);g.fill();g.stroke()
 g.textAlign='left';g.fillStyle=sel?'#ffffff':color;g.fillText(name,px+8,y+4)
 g.restore()
 return [px,y-10,tw,20]
}
let labels=[]
function arrangement(g,w,h,beat){
 const m=metric=cameraFor(w,h),{project:P,flat,n}=m,rows=order(),lift=opts.height/100
 labels=[];if(native)noteHits=[]
 g.save()
 g.fillStyle=flat?'#030e20ed':'#020b1eb0';g.fillRect(0,0,w,h)
 const start=-.5,end=n-.5
 const quad=(a,b,k,l,y=0)=>[P(a,k,y),P(b,k,y),P(b,l,y),P(a,l,y)]
 if(!flat){
  for(let j=-20;j<54;j+=2)line(g,P(j,-n),P(j,n*2),'#3c8dd51c',.9)
  for(let j=-n;j<n*2;j++)line(g,P(-20,j-.5),P(51,j-.5),'#408eef24',.84)
  poly(g,quad(0,32,start,end,-.13),'#071730e3','#4698da89')
 }
 const sorted=rows.map((i,k)=>({k,i,depth:P(16,k)[2]})).sort((a,b)=>a.depth-b.depth)
 for(const {k,i} of sorted){
  const t=tracks[i],c=t.color,s=i===focus
  poly(g,quad(0,32,k-.458,k+.458),s?c+'24':'#0b213cc4',s?c+'bb':'#5e9dd555',s?1.2:.65)
  if(native){drawLane(g,m,k,t,i,beat,lift,quad);continue}
  const begin=t.offset+(t.id===12?16:0),finish=t.offset+durationBeats(t)
  if(begin<finish)poly(g,quad(begin,finish,k-.429,k+.429),c+(s?'36':'19'),c+(s?'99':'5a'),.85)
  for(let b=0;b<=32;b++){
   line(g,P(b,k-.44),P(b,k+.44),b%4?'#8ecbff10':'#a9e2ff47',b%4?.65:1)
  }
  g.save();g.globalAlpha=audible(t)?1:.27
  if(t.kind==='midi'){
   const ns=clip(t).notes,keys=[...new Set(ns.map(n=>n[2]))].sort((a,b)=>a-b)
   for(const [b0,duration,key,vel] of ns){
    const b=t.offset+b0,e=Math.min(32,b+duration)
    if(b>=32)continue
    const hot=active&&beat>=b&&beat<e
    const row=k+(keys.length>1?.5-keys.indexOf(key)/(keys.length-1):0)*.55
    if(flat){
     const [x,y]=P(b,row),[r]=P(e,row)
     g.fillStyle=hot?'white':c;g.beginPath();g.roundRect(x+1,y-2.45,Math.max(2,r-x-1.25),4.9,1.3);g.fill()
     if(hot)glow(g,x,y,12,c,.57)
    }else noteBox(g,P,b,Math.min(32,Math.max(b+.122,e-.018)),row-.092,row+.092,.31*lift*vel/115,c,hot)
   }
  }else{
   const p=clip(t).peaks
   const points=[],base=[]
   for(let j=0;j<p.length;j++){
    const b=t.offset+t.span*(j+.5)/p.length
    if(b>=32)break
    const v=p[j]/100
    if(flat){
     const [x,y]=P(b,k),half=v*.379*(m.bottom-m.top)/n
     line(g,[x,y-half],[x,y+half],c,Math.max(1,(w-m.x0)/p.length*.75))
    }else{
     const v3=v*lift*.86+.022,high=P(b,k,v3),low=P(b,k+.25)
     points.push(high);base.push(low)
     line(g,P(b,k-.26),high,c+'73',.86)
     line(g,low,high,c+'af',.95)
    }
   }
   if(!flat&&points.length){
    poly(g,[...points,...base.reverse()],c+'3d')
    g.beginPath();for(const p of points)g.lineTo(p[0],p[1])
    g.lineWidth=1.25;g.strokeStyle=c;g.stroke()
   }
  }
  g.restore()
 }
 const far=flat||cos(camera.yaw)>0?start:end
 g.font='11px ui-monospace, Menlo, monospace';g.textAlign='center';g.fillStyle='#cedeef'
 let previous=null
 for(const j of native?barMarks():[0,4,8,12,16,20,24,28]){
  const [x,y]=P(j,far)
  if(previous&&hypot(x-previous[0],y-previous[1])<22)continue
  g.fillText(native?barAt(pageStart+j).bar:song.first+j/4,x+3,y-8);previous=[x,y]
 }
 if(beat>=0&&beat<=32){
 const u=P(beat,start),v=P(beat,end)
 g.save();g.shadowColor='#7fffff';g.shadowBlur=8
 if(!flat){
  poly(g,[u,v,P(beat,end,1.04),P(beat,start,1.04)],'#7beaff20','#76f7ff66')
  line(g,P(beat,start,1.04),P(beat,end,1.04),'#89efff',1.25)
 }
 line(g,u,v,'#deffff',1.45);dot(g,u[0],u[1],3,'#eaffff');g.restore()
 }
 if(opts.names||flat){
  const left=flat||cos(camera.yaw)>0?0:32
  for(const {k,i} of sorted){
   const t=tracks[i],s=i===focus,[x,y]=P(left,k)
   if(flat){
    g.fillStyle=s?t.color:'#d3e6fc';g.textAlign='left';g.font=(s?'600 ':'500 ')+'12px -apple-system,sans-serif'
    g.fillRect(9,y-8,3,16);g.fillText(native?t.name.slice(0,18):t.name.slice(0,13),18,y+4,m.x0-23);labels.push([i,0,y-16,m.x0,32])
   }else if(x>-30&&x<w+25&&y>50&&y<h-49){
    let ty=y
    if(!s&&labels.some(l=>abs(l[2]+10-ty)<20&&abs(l[1]-x+55)<64))continue
    const box=tag(g,t.name,x-(native?102:67),ty,t.color,s,w)
    labels.push([i,...box])
   }
  }
 }
 g.restore()
}
function morph(g,w,h,anim){
 const m=cameraFor(w,h),source=layoutSky(w,h)
 order().forEach((i,k)=>{
  const t=tracks[i],c=t.color,[x,y,r]=source[i]
  const arr=t.kind==='audio'?clip(t).peaks:clip(t).notes
  for(const [j,n] of arr.entries()){
   const b=t.offset+(t.kind==='audio'?j/arr.length*t.span:n[0])
   if(b>32||b<0)continue
   const f=clamp((anim-b*.005-k*.014)/.71),s=f*f*(3-2*f),q=sin(s*PI)
   const a=j*2.4+clock*.28,[tx,ty]=m.project(b,k,t.kind==='audio'?n/130:.22)
   const px=lerp(x+cos(a)*r,tx,s)+q*w*.084*sin(a),py=lerp(y+sin(a)*r,ty,s)+q*h*.17*cos(a)
   g.globalAlpha=q
   dot(g,px,py,t.kind==='audio'?1.08:2,c)
   if(j%4===0)glow(g,px,py,11,c,.64*q)
  }
 })
 g.globalAlpha=1
}
