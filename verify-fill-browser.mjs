import {spawn} from "node:child_process";
import {mkdtemp,writeFile} from "node:fs/promises";
import {tmpdir} from "node:os";
import {join} from "node:path";
import assert from "node:assert/strict";
const dir=await mkdtemp(join(tmpdir(),"bd-chrome-"));
const proc=spawn(process.env.CHROME_BIN || "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",["--headless","--disable-gpu","--disable-background-timer-throttling","--no-first-run","--autoplay-policy=no-user-gesture-required","--remote-debugging-port=48570","--user-data-dir="+dir,"about:blank"],{stdio:"ignore"});
const wait=ms=>new Promise(r=>setTimeout(r,ms));
try{
let list;for(let i=0;i<50&&!list;i++){try{list=await(await fetch("http://127.0.0.1:48570/json/list")).json()}catch{await wait(150)}}
assert.ok(list?.length,"Chrome local debugging not reachable");
const ws=new WebSocket(list[0].webSocketDebuggerUrl); await new Promise((resolve,reject)=>{ws.onopen=resolve;ws.onerror=reject});
const pending=new Map();let id=0;
ws.onmessage=({data})=>{let m=JSON.parse(data);if(pending.has(m.id)){const [yes,no]=pending.get(m.id);pending.delete(m.id);m.error?no(m.error):yes(m.result)}};
const call=(method,params={})=>new Promise((yes,no)=>{pending.set(++id,[yes,no]);ws.send(JSON.stringify({id,method,params}))});
await call("Page.enable");
await call("Page.addScriptToEvaluateOnNewDocument",{source:`const Base=AudioContext;
window.AudioContext=class extends Base{
 constructor(opts){super(opts);window.witness=this;window.scope=this.createAnalyser();}
 createGain(){const gain=super.createGain();gain.connect(window.scope);return gain;}
};`});
const js=async expression=>{
const r=await call("Runtime.evaluate",{expression,returnByValue:true});if(r.exceptionDetails)throw Error(JSON.stringify(r.exceptionDetails));return r.result.value;
};
const root="http://127.0.0.1:48795";
await call("Page.navigate",{url:root});await wait(600);
assert.equal(await js('document.querySelectorAll(".step").length'),176);
assert.equal(await js('typeof window.witness'),"undefined");
const q=()=>js('(()=>{let v=new Float32Array(window.scope.fftSize);window.scope.getFloatTimeDomainData(v);return Math.max(...v.map(Math.abs));})()');
await js('document.querySelector("#play").click()');
for(let i=0;i<30&&await js('document.querySelector("#status").innerText')!=="Playing";i++)await wait(100);
assert.equal(await js('document.querySelector("#status").innerText.toLowerCase()'),"playing");
assert.equal(await js('window.witness.sampleRate'),44100);
let peak=0;
for(let i=0;i<20;i++){peak=Math.max(peak,await q());await wait(70);}
assert.ok(peak>.04,"live audio peak "+peak);
assert.ok(await js('document.querySelectorAll(".step.current").length')===11);
console.log("Web Audio started; actual 44.1 kHz worklet, peak",peak);

await js('document.querySelector("#fill-panel summary").click()');
assert.equal(await js('document.querySelector("#fill-value").textContent'),"OFF");
const score=()=>js('JSON.stringify([...document.querySelectorAll(".step")].map(b=>b.getAttribute("aria-label")))');
const prior=await score();
await js('(()=>{const f=document.querySelector("#fill-intensity");f.value=86;f.dispatchEvent(new Event("input"));})()');
assert.equal(await js('document.querySelector("#fill-value").textContent'),"86%");
for(const [width,height] of [[390,844],[1440,900]]) {
  await call('Emulation.setDeviceMetricsOverride',{width,height,deviceScaleFactor:1,mobile:width<500});
  const xy=await js('(()=>{const r=document.querySelector("#manual-fill").getBoundingClientRect();return {x:Math.round(r.x+r.width/2),y:Math.round(r.y+r.height/2)};})()');
  assert.ok(xy.x>0&&xy.x<width&&xy.y>0&&xy.y<height,JSON.stringify(xy));
  if(width<500){
    await call("Input.dispatchTouchEvent",{type:"touchStart",touchPoints:[xy]});
    assert.equal(await js('document.querySelector("#manual-fill").getAttribute("aria-pressed")'),"true");
    await call("Input.dispatchTouchEvent",{type:"touchEnd",touchPoints:[]});
  }else{
    await js('document.querySelector("#manual-fill").focus()');
    await call('Input.dispatchKeyEvent',{type:'rawKeyDown',code:'Space',key:' ',windowsVirtualKeyCode:32});
    assert.equal(await js('document.querySelector("#manual-fill").getAttribute("aria-pressed")'),"true");
    await call('Input.dispatchKeyEvent',{type:'keyUp',code:'Space',key:' ',windowsVirtualKeyCode:32});
  }
  assert.equal(await js('document.querySelector("#manual-fill").getAttribute("aria-pressed")'),"false");
  assert.equal(await js('document.querySelector("#status").innerText.toLowerCase()'),"playing");
  const shot=await call('Page.captureScreenshot',{format:'png'});
  await writeFile('../fill-'+width+'.png',Buffer.from(shot.data,'base64'));
}
assert.equal(await score(),prior,"grid unchanged");
await call('Page.reload');await wait(650);
assert.equal(await js('document.querySelector("#fill-value").textContent'),"86%");
console.log("PASS: live Web Audio, touch/keyboard, viewport sizing, persistent intensity, and unchanged pattern.");
}finally{proc.kill();}
