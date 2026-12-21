const root=document.getElementById('ep-live')
const $=s=>root.querySelector(s), $$=s=>Array.from(root.querySelectorAll(s)), el=id=>$('[data-id="'+id+'"]')
const {sin,cos,abs,PI,hypot}=Math,TAU=PI*2,clamp=(v,a=0,b=1)=>Math.max(a,Math.min(b,v)),lerp=(a,b,u)=>a+(b-a)*u
const icons={
 orbit:"M21 12a9 9 0 1 1-9-9 M12 8a4 4 0 1 0 4 4 M21 5a2 2 0 1 1-4 0 2 2 0 1 1 4 0",
 list:"M3 5h7m3 0h8M3 12h4m3 0h9M3 19h11m3 0h4",
 cube:"M12 2 2.8 7v10l9.2 5 9.2-5V7L12 2zm0 20V12m-9-5 9 5 9-5",
 add:"M2 9v6m4-10v14m4-12v10m4-5h8m-4-4v8",
 settings:"M3 6h4m4 0h10M3 18h10m4 0h4M3 12h10m4 0h4M9 4a2 2 0 1 0 .01 4A2 2 0 1 0 9 4m6 6a2 2 0 1 0 .01 4A2 2 0 1 0 15 10m0 6a2 2 0 1 0 .01 4A2 2 0 1 0 15 16",
 chat:"M21 5a2 2 0 0 0-2-2H5a2 2 0 0 0-2 2v16l5-4h11a2 2 0 0 0 2-2zM7 8h10M7 12h6",
 unfold:"M3 4h6m5 0h7M3 12h18M3 20h7m5 0h6",
 plus:"M5 12h14M12 5v14",minus:"M5 12h14",close:"M5 5l14 14M5 19 19 5",focus:"M3 9V3h6m6 0h6v6M3 15v6h6m6 0h6v-6M15 12a3 3 0 1 1-6 0 3 3 0 0 1 6 0",
 send:"M12 20V4M5 11l7-7 7 7",trash:"M3 5h18m-13 0V2h8v3M5 5l1 16h12l1-16M10 9v8m4-8v8",undo:"M9 4 3 10l6 6M4 10h10a6 6 0 0 1 6 6v3",
 back:"M5 5v14M19 5 8 12l11 7z",play:"M7 4l13 8-13 8z",pause:"M6 5h4v14H6zM14 5h4v14h-4z",
 audio:"M2 10v4m4-8v12m4-15v18m4-15v12m4-9v6m4-5v4",midi:"M2 18h6m1-6h5m2-6h6m-8 12h5M3 6h3",
 move:"M3 12h18M12 3v18M8 7l4-4 4 4M8 17l4 4 4-4M7 8l-4 4 4 4m10-8 4 4-4 4",
 swap:"M3 7h17l-4-4M21 17H4l4 4",spark:"m12 2 2.5 7.5L22 12l-7.5 2.5L12 22l-2.5-7.5L2 12l7.5-2.5z"
}
function icon(key,size=17){
 const fill=['play','pause','back','spark'].includes(key)?'currentColor':'none'
 return '<svg aria-hidden="true" width="'+size+'" height="'+size+'" viewBox="0 0 24 24" fill="'+fill+'" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round"><path d="'+icons[key]+'"/></svg>'
}
$$('[data-icon]').forEach(b=>b.insertAdjacentHTML('afterbegin',icon(b.dataset.icon)))
const palettes={
 Aurora:['#4cdeff','#ffa469','#bd90ff','#ff81ce','#66f5bb','#75a2ff','#fbd975','#4ff2ed','#ff7690','#b9ee79'],
 Plasma:['#fb89ea','#ff9259','#8c86ff','#fe597d','#ffd278','#60dbff','#ff79a1','#cc89ff','#ffc38b','#eeb8ff'],
 Ice:['#63e7ff','#6caaff','#97d9ff','#8b99ff','#5cffe7','#60c5ff','#b4ebff','#779bff','#78efff','#9bfff1']
}
const opts={motion:!matchMedia('(prefers-reduced-motion: reduce)').matches,names:true,density:80,height:100,palette:'Aurora'}
let dismiss
function toast(s){clearTimeout(dismiss);el('toast').textContent=s;el('toast').hidden=false;dismiss=setTimeout(()=>el('toast').hidden=true,2600)}
function fit(c){
 const w=c.clientWidth,h=c.clientHeight,d=Math.min(devicePixelRatio||1,2)
 if(c.width!==Math.round(w*d)||c.height!==Math.round(h*d)){c.width=Math.round(w*d);c.height=Math.round(h*d)}
 const g=c.getContext('2d');g.setTransform(d,0,0,d,0,0);return [g,w,h]
}
