// SPDX-License-Identifier: GPL-2.0-or-later
const STATES={
  flight:["In progress","--flight"],spec:["Up next","--spec"],blocked:["Blocked","--blocked"],idea:["Idea","--idea"],
  parked:["Future enhancement","--parked"],done:["Complete","--done"],cancelled:["Cancelled","--cancelled"]};
const STATE_MERGED_INTO={retired:"cancelled"};
const stateOf=i=>STATE_MERGED_INTO[i.state]||i.state;
const CLOSED=new Set(["done","retired","cancelled"]);
const ORDER=["flight","spec","blocked","idea","parked","done","closed"];
const BAND={
  flight:{t:"In progress",p:"Being worked on now.",states:["flight"],v:"--flight"},
  spec:{t:"Up next",p:"Worked out and ready to start.",states:["spec"],v:"--spec"},
  blocked:{t:"Blocked",p:"Waiting on something else to land first.",states:["blocked"],v:"--blocked"},
  idea:{t:"Ideas",p:"Not worked out yet.",states:["idea"],v:"--idea"},
  parked:{t:"Future enhancement",p:"Not planned yet.",states:["parked"],v:"--parked"},
  done:{t:"Complete",p:"Finished. Kept for reference and dependencies.",states:["done"],v:"--done"},
  closed:{t:"Cancelled",p:"Dropped or replaced by something else.",states:["cancelled","retired"],v:"--cancelled"}};
const AREAS=[
  {id:"app",t:"Scan client",p:"The scan client, its engine and libft: everything you use to scan, in the browser.",prefix:"2",ms:["0","1","2"],v:"--a-app"},
  {id:"sancho",t:"Scan server",p:"Retire the Debian box: a Pico 2 W does what ftwebd does.",prefix:"3",ms:["3"],v:"--a-sancho"},
  {id:"product",t:"Hardware product",p:"Plug it in, scan from a phone, padlock in the browser, get paid.",prefix:"4",ms:["4"],v:"--a-product"},
  {id:"bonkers",t:"Bonkers tier",p:"The fun stuff. No dates.",prefix:"5",ms:["5"],v:"--a-bonkers"}];
const CHAINS=[["3.6","3.8","4.1","4.2"],["4.3","4.4","4.5"],["3.3","3.7"],["1.7","1.9"]];

let db=null, canWrite=true, items=new Map(), decisions=[], areaOver={}, sel=null, editing=null, arOpen=false, loaded=false;
const TYPES={issue:"Issue",enhancement:"Enhancement"};
const load=(k,def)=>{try{const v=JSON.parse(localStorage.getItem(k)||"null");return Array.isArray(v)?new Set(v):new Set(def)}catch(e){return new Set(def)}};
const store=(k,s)=>{try{localStorage.setItem(k,JSON.stringify([...s]))}catch(e){}};
const folded=load("rm-folded",["done","closed"]);
const areaOff=load("rm-area-off",[]);
const offType=new Set();
const $=id=>document.getElementById(id);
const esc=s=>String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]));
const setStatus=(t,warn)=>{$("status").textContent=t;$("status").classList.toggle("warn",!!warn)};
const byCode=(a,b)=>{const x=a.split(".").map(Number),y=b.split(".").map(Number);return x[0]-y[0]||x[1]-y[1]};
const areas=()=>AREAS.map(a=>{const o=areaOver[a.id]||{};return {...a,...(o.title?{t:o.title}:{}),...(typeof o.desc==="string"?{p:o.desc}:{})}});
const areaOf=i=>AREAS.some(a=>a.id===i.area)?i.area:(AREAS.find(a=>a.ms.includes(String(i.milestone)))||AREAS[0]).id;
const areaById=id=>areas().find(a=>a.id===id)||areas()[0];
const areaIdx=id=>AREAS.findIndex(a=>a.id===id);
const bandOf=i=>ORDER.find(b=>BAND[b].states.includes(i.state))||"idea";
const visible=i=>!areaOff.has(areaOf(i))&&!offType.has(i.type||"enhancement");

function renderFilters(){
  const f=$("filters");f.replaceChildren();
  const all=[...items.values()];
  areas().forEach(a=>{
    const n=all.filter(i=>areaOf(i)===a.id&&!CLOSED.has(i.state)).length;
    const b=document.createElement("button");
    b.className="chip";b.type="button";b.setAttribute("aria-pressed",!areaOff.has(a.id));b.title=a.p;
    b.innerHTML=`<span class="dot" style="background:var(${a.v})"></span>${esc(a.t)}<span class="count">${n}</span>`;
    b.onclick=()=>{areaOff.has(a.id)?areaOff.delete(a.id):areaOff.add(a.id);store("rm-area-off",areaOff);render()};
    f.appendChild(b);
  });
  const sep=document.createElement("span");sep.className="sep";sep.setAttribute("aria-hidden","true");f.appendChild(sep);
  Object.entries(TYPES).forEach(([k,label])=>{
    const n=all.filter(i=>(i.type||"enhancement")===k&&!CLOSED.has(i.state)).length;
    const b=document.createElement("button");
    b.className="chip type";b.type="button";b.setAttribute("aria-pressed",!offType.has(k));
    b.innerHTML=`${label}<span class="count">${n}</span>`;
    b.onclick=()=>{offType.has(k)?offType.delete(k):offType.add(k);render()};
    f.appendChild(b);
  });
  if(canWrite&&loaded){
    const e=document.createElement("button");e.className="btn small";e.type="button";e.textContent="Edit areas";e.onclick=openAreas;
    f.appendChild(e);
  }
}
function renderStats(){
  const all=[...items.values()],open=all.filter(i=>!CLOSED.has(i.state));
  const n=s=>all.filter(i=>i.state===s).length;
  $("stats").innerHTML=all.length?`<span><b>${open.length}</b> open</span><span><b>${n("flight")}</b> in progress</span><span><b>${n("blocked")}</b> blocked</span><span><b>${open.filter(i=>i.type==="issue").length}</b> open issues</span><span><b>${n("done")}</b> complete</span><span><b>${n("retired")+n("cancelled")}</b> cancelled</span>`:"";
  document.dispatchEvent(new CustomEvent("roadmap-counts",{detail:{open:open.length,flight:n("flight"),done:n("done"),issues:open.filter(i=>i.type==="issue").length}}));
}
function cardHTML(i){
  const a=areaById(areaOf(i));const [label]=STATES[stateOf(i)]||STATES.idea;
  const deps=(i.deps||[]).filter(Boolean);const gone=i.state==="retired"||i.state==="cancelled";
  return `<button type="button" class="card${i.active?" now":""}${gone?" closed":""}" id="c-${esc(i.code)}" data-id="${esc(i.code)}" style="--c:var(${a.v})">
    <span class="row"><span class="id">${esc(i.code)}${i.branch?" · "+esc(i.branch):""}</span><span class="st">${i.active?"active · ":""}${esc(a.t)}${gone?" · "+label:""}</span></span>
    ${i.type==="issue"?`<span class="tag">Issue</span>`:""}<span class="t">${esc(i.title)}</span>${i.desc?`<span class="d">${esc(i.desc)}</span>`:""}
    ${i.note?`<span class="note">${esc(i.note)}</span>`:""}
    ${deps.length?`<span class="deps">waits on ${deps.map(esc).join(", ")}</span>`:""}</button>`;
}
function renderBands(){
  const root=$("bands");
  root.innerHTML=ORDER.map(b=>{
    const B=BAND[b];
    const its=[...items.values()].filter(i=>bandOf(i)===b);
    const vis=its.filter(visible).sort((x,y)=>areaIdx(areaOf(x))-areaIdx(areaOf(y))||byCode(x.code,y.code));
    const fold=folded.has(b),hidden=its.length-vis.length;
    return `<section class="band${fold?" folded":""}" aria-labelledby="b-${b}">
      <div class="band-head">
        <h2><button type="button" class="band-toggle" id="b-${b}" data-fold="${b}" aria-expanded="${!fold}"><span class="dot" style="background:var(${B.v})"></span>${B.t}<span class="count">${loaded?vis.length+(hidden?" of "+its.length:""):""}</span><span class="chev" aria-hidden="true">${fold?"Show":"Hide"}</span></button></h2>
        <p>${B.p}</p>
        ${canWrite&&loaded&&!fold&&b!=="closed"?`<button type="button" class="btn small" data-add="${b}">Add item</button>`:""}
      </div>
      ${fold?"<div></div>":`<div class="cards">${vis.map(cardHTML).join("")||`<div class="empty">${!loaded?"Loading…":its.length?"All hidden by the filters above.":"Nothing here right now."}</div>`}</div>`}
    </section>`}).join("");
  root.querySelectorAll(".card").forEach(c=>c.onclick=()=>openCard(c.dataset.id));
  root.querySelectorAll("[data-fold]").forEach(t=>t.onclick=()=>{const b=t.dataset.fold;folded.has(b)?folded.delete(b):folded.add(b);store("rm-folded",folded);renderBands();$("b-"+b)?.focus()});
  root.querySelectorAll("[data-add]").forEach(b=>b.onclick=()=>addItem(b.dataset.add));
  highlight();
}
function upstream(id,acc=new Set()){(items.get(id)?.deps||[]).forEach(d=>{if(!acc.has(d)){acc.add(d);upstream(d,acc)}});return acc}
function downstream(id,acc=new Set()){items.forEach(i=>{if((i.deps||[]).includes(id)&&!acc.has(i.code)){acc.add(i.code);downstream(i.code,acc)}});return acc}
function highlight(){
  document.querySelectorAll(".card").forEach(c=>c.classList.remove("sel","dep","next"));
  if(!sel)return;
  upstream(sel).forEach(d=>document.getElementById("c-"+d)?.classList.add("dep"));
  downstream(sel).forEach(d=>document.getElementById("c-"+d)?.classList.add("next"));
  document.getElementById("c-"+sel)?.classList.add("sel");
}
function renderChains(){
  $("chains").innerHTML=CHAINS.map(ch=>`<div class="chain">${ch.map(id=>{const i=items.get(id);
    if(!i)return `<span class="n off">${esc(id)}</span>`;
    return `<span class="n${CLOSED.has(i.state)?" off":""}" tabindex="0" role="button" data-id="${esc(id)}"><b style="font:500 11px var(--f-mono);color:var(${(STATES[stateOf(i)]||STATES.idea)[1]})">${esc(id)}</b> ${esc(i.title)}</span>`}).join('<span class="arr" aria-hidden="true">→</span>')}</div>`).join("");
  document.querySelectorAll(".chain .n[data-id]").forEach(n=>{
    const go=()=>{const i=items.get(n.dataset.id);if(!i)return;
      let changed=false;const b=bandOf(i),a=areaOf(i);
      if(folded.has(b)){folded.delete(b);store("rm-folded",folded);changed=true}
      if(areaOff.has(a)){areaOff.delete(a);store("rm-area-off",areaOff);changed=true}
      if(offType.has(i.type||"enhancement")){offType.delete(i.type||"enhancement");changed=true}
      if(changed)render();
      sel=i.code;highlight();document.getElementById("c-"+sel)?.scrollIntoView({behavior:matchMedia("(prefers-reduced-motion:reduce)").matches?"auto":"smooth",block:"center"})};
    n.onclick=go;n.onkeydown=e=>{if(e.key==="Enter"||e.key===" "){e.preventDefault();go()}};
  });
}
function renderDecisions(){
  const ul=$("decisions");ul.replaceChildren();
  decisions.slice().sort((a,b)=>(a.done-b.done)||(a.order-b.order)).forEach(d=>{
    const li=document.createElement("li");li.className=d.done?"done":"";
    const cb=document.createElement("input");cb.type="checkbox";cb.id="dec-"+d.id;cb.checked=!!d.done;cb.disabled=!canWrite;
    cb.onchange=()=>write(db.doc("decisions/"+d.id).update({done:cb.checked}));
    const lab=document.createElement("label");lab.htmlFor=cb.id;
    if(d.ref){const b=document.createElement("b");b.textContent=d.ref+" ";lab.appendChild(b)}
    const sp=document.createElement("span");sp.textContent=d.text;lab.appendChild(sp);
    li.append(cb,lab);ul.appendChild(li);
  });
  if(!decisions.length){const li=document.createElement("li");li.className="count";li.textContent=loaded?"No decisions waiting.":"Loading…";ul.appendChild(li)}
  $("adddec").hidden=!canWrite||!loaded;
}
function render(){renderStats();renderFilters();renderBands();renderChains();renderDecisions()}

async function write(p){
  try{await p;return true}
  catch(e){
    if(e&&e.code==="invalid_argument"&&!editing&&!arOpen){canWrite=false;render();setStatus("You can view this roadmap but not change it.",true)}
    else setStatus("Couldn't save: "+(e&&e.message||"unknown error")+". Try again.",true);
    return false}
}

function openCard(id){
  sel=id;highlight();
  if(!canWrite||!db)return;
  const i=items.get(id);if(!i)return;
  editing={...i,area:areaOf(i)};fillEditor();
}
function editorHeading(){
  const i=editing;
  $("ed-h").textContent=i.isNew?"New item":"Edit "+i.code;
  $("ed-meta").textContent=i.isNew?"Will be item "+i.code:(i.updated?"Last changed "+new Date(i.updated).toLocaleString():"");
}
function fillEditor(){
  const i=editing;editorHeading();
  $("ed-states").replaceChildren(...Object.entries(STATES).map(([k,[label,v]])=>{
    const b=document.createElement("button");b.type="button";b.style.setProperty("--c",`var(${v})`);
    b.setAttribute("aria-pressed",stateOf(i)===k);b.innerHTML=`<span class="dot" style="background:var(${v})"></span>${label}`;
    b.onclick=()=>{editing.state=k;[...$("ed-states").children].forEach(x=>x.setAttribute("aria-pressed",x===b))};return b}));
  $("ed-area").replaceChildren(...areas().map(a=>{const o=document.createElement("option");o.value=a.id;o.textContent=a.t;o.selected=a.id===i.area;return o}));
  $("ed-active").checked=!!i.active;$("ed-type").value=i.type||"enhancement";
  $("ed-title").value=i.title||"";$("ed-desc").value=i.desc||"";$("ed-branch").value=i.branch||"";
  $("ed-deps").value=(i.deps||[]).join(", ");$("ed-note").value=i.note||"";
  $("ed-del").hidden=!!i.isNew;$("ed-del").textContent="Delete item";$("ed-del").dataset.armed="";
  $("ed-status").textContent="";
  $("shade").hidden=false;$("editor").hidden=false;$("ed-title").focus();
}
function closeEditor(){editing=null;$("editor").hidden=true;if(!arOpen)$("shade").hidden=true}
function nextCode(areaId){
  const a=AREAS.find(x=>x.id===areaId)||AREAS[0];let max=0;
  items.forEach(i=>{const [p,n]=String(i.code).split(".");if(p===a.prefix)max=Math.max(max,+n||0)});
  return a.prefix+"."+(max+1);
}
function addItem(b){
  const area=(AREAS.find(a=>!areaOff.has(a.id))||AREAS[0]).id;
  editing={isNew:true,area,code:nextCode(area),milestone:AREAS.find(a=>a.id===area).prefix,state:BAND[b].states[0],type:"enhancement",title:"",desc:"",deps:[],branch:"",note:"",active:false};
  fillEditor();
}
$("ed-area").onchange=()=>{
  if(!editing)return;editing.area=$("ed-area").value;
  if(editing.isNew){editing.code=nextCode(editing.area);editing.milestone=AREAS.find(a=>a.id===editing.area).prefix;editorHeading()}
};
$("ed-close").onclick=$("ed-cancel").onclick=closeEditor;
$("ed-save").onclick=async()=>{
  const title=$("ed-title").value.trim();
  if(!title){$("ed-status").textContent="Give the item a title before saving.";return}
  const body={code:editing.code,milestone:String(editing.milestone??""),area:$("ed-area").value,state:editing.state,active:$("ed-active").checked&&!CLOSED.has(editing.state),type:$("ed-type").value,title,
    desc:$("ed-desc").value.trim(),branch:$("ed-branch").value.trim(),note:$("ed-note").value.trim(),
    deps:$("ed-deps").value.split(/[,\s]+/).map(s=>s.trim()).filter(s=>/^\d+\.\d+$/.test(s)&&s!==editing.code),
    updated:new Date().toISOString()};
  $("ed-save").disabled=true;
  const ok=await write(editing.isNew?db.doc("items/"+body.code).set(body):db.doc("items/"+body.code).update(body));
  $("ed-save").disabled=false;
  if(ok){const b=bandOf(body);closeEditor();
    setStatus("Saved "+body.code+", now under "+BAND[b].t+(folded.has(b)?" (folded: click its name to open it)":"")+".")}
  else $("ed-status").textContent=$("status").textContent;
};
$("ed-del").onclick=async()=>{
  const b=$("ed-del");
  if(!b.dataset.armed){b.dataset.armed="1";b.textContent="Click again to delete "+editing.code;return}
  const code=editing.code;
  if(await write(db.doc("items/"+code).delete())){closeEditor();setStatus("Deleted "+code+".")}
};
$("adddec").onsubmit=async e=>{
  e.preventDefault();const t=$("newdec").value.trim();if(!t||!db)return;
  const m=t.match(/^(\d+\.\d+)\s+(.*)$/);
  const order=decisions.reduce((a,d)=>Math.max(a,d.order||0),0)+1;
  if(await write(db.collection("decisions").add({text:m?m[2]:t,ref:m?m[1]:"",done:false,order})))$("newdec").value="";
};

function openAreas(){
  if(!canWrite||!db)return;
  arOpen=true;
  $("ar-list").replaceChildren(...areas().map(a=>{
    const fs=document.createElement("fieldset");fs.style.setProperty("--c",`var(${a.v})`);fs.dataset.id=a.id;
    fs.innerHTML=`<legend>${esc(a.t)}</legend><label>Name<input type="text" data-f="title" value="${esc(a.t)}"></label><label>Description<textarea data-f="desc">${esc(a.p)}</textarea></label>`;
    return fs}));
  $("ar-status").textContent="";
  $("shade").hidden=false;$("areditor").hidden=false;$("ar-list").querySelector("input")?.focus();
}
function closeAreas(){arOpen=false;$("areditor").hidden=true;if(!editing)$("shade").hidden=true}
$("ar-close").onclick=$("ar-cancel").onclick=closeAreas;
$("ar-save").onclick=async()=>{
  const cur=areas();const ops=[];let bad=false;
  $("ar-list").querySelectorAll("fieldset").forEach(fs=>{
    const id=fs.dataset.id,title=fs.querySelector('[data-f="title"]').value.trim(),desc=fs.querySelector('[data-f="desc"]').value.trim();
    if(!title){bad=true;return}
    const a=cur.find(x=>x.id===id);
    if(a&&(a.t!==title||a.p!==desc))ops.push(db.doc("areas/"+id).set({title,desc,updated:new Date().toISOString()}));
  });
  if(bad){$("ar-status").textContent="Every area needs a name.";return}
  if(!ops.length){closeAreas();return}
  $("ar-save").disabled=true;
  const ok=await write(Promise.all(ops));
  $("ar-save").disabled=false;
  if(ok){closeAreas();setStatus("Saved the areas.")}else $("ar-status").textContent=$("status").textContent;
};

$("shade").onclick=()=>{if(editing)closeEditor();if(arOpen)closeAreas()};
document.addEventListener("keydown",e=>{if(e.key!=="Escape")return;if(editing)closeEditor();else if(arOpen)closeAreas()});

render();
(async()=>{
  db=typeof claude!=="undefined"?await claude.use("db"):null;
  if(!db){setStatus("The roadmap data can't be loaded in this view. Open it on claude.ai while signed in.",true);return}
  const user=await claude.use("user");
  const w=user?await user.can("data.write"):null;
  if(w===false)canWrite=false;
  let got={items:false,decisions:false};
  const timer=setTimeout(()=>{if(!loaded)setStatus("The roadmap can't be reached yet. It will appear when the connection comes back.",true)},10000);
  const done=()=>{if(got.items&&got.decisions&&!loaded){loaded=true;clearTimeout(timer);
    setStatus(items.size?(canWrite?"":"View only: you can't change this roadmap."):"The roadmap is empty. Use Add item in any state to start.",!canWrite);render()}};
  db.collection("items").onSnapshot(s=>{
    items=new Map(s.docs.map(d=>{const x=d.data();return [x.code||d.id,{...x,code:x.code||d.id,deps:Array.isArray(x.deps)?x.deps.map(String):[]}]}));
    if(!s.metadata.fromCache)got.items=true;done();if(loaded)render();
  },e=>{clearTimeout(timer);setStatus("The roadmap stopped updating ("+e.code+"). Reload the page to try again.",true)});
  db.collection("areas").onSnapshot(s=>{
    areaOver={};s.docs.forEach(d=>{areaOver[d.id]=d.data()});if(loaded)render();
  },()=>{});
  db.collection("decisions").onSnapshot(s=>{
    decisions=s.docs.map(d=>({id:d.id,...d.data()}));
    if(!s.metadata.fromCache)got.decisions=true;done();if(loaded)renderDecisions();
  },e=>{clearTimeout(timer);setStatus("Decisions stopped updating ("+e.code+"). Reload the page to try again.",true)});
})();
