// Live stems from this computer: the XZ Mods app's own stems server (builder/live_stems_service.py,
// src-tauri/src/live_stems.rs). Off until the user turns it on on this page; it never starts by itself.
// The XZ uses it when its MODS setting LIVE STEMS is on. It works beside OverCue Desktop's Live Stems: when both run,
// the XZ uses this app's server (the helper prefers a server that announces itself for the XZ).
// liveStemsView and liveStemsEngine are pure, so tools/verify_live_stems_page.mjs checks them without a window.
const LIVE_STEMS_TRACK={
  library:'reading the library on the USB',fetching:'copying the track from the XZ',decoding:'decoding',
  separating:'separating',complete:'stems ready',failed:'not possible',
};
function liveStemsDeck(unit,deck){
  const line=XZTemplate`Deck ${deck.deck}: `;
  if(!deck.answering)return line+XZText('no answer yet');
  const track=deck.track;
  if(!track)return line+XZText('waiting for a track without stems');
  let text=XZText(LIVE_STEMS_TRACK[track.state]||track.state);
  if(track.state==='fetching'&&track.size)text+=' '+Math.floor(100*track.fetched/track.size)+'%';
  if(track.pages&&track.state!=='failed')text+=' · '+Math.floor(100*track.built/track.pages)+'%';
  if(track.state==='failed'&&track.error)text+=': '+track.error;
  if(deck.bound&&deck.needed)text+=' · '+XZTemplate`${Math.floor(100*deck.in_ram/deck.needed)}% in the XZ's memory`;
  return line+text;
}
function liveStemsView(state){
  if(!state||!state.running){
    return {running:false,status:state&&state.error?XZText('Live stems stopped'):XZText('Off'),
      detail:state&&state.error?state.error:'',decks:[],cache:''};
  }
  const status=state.status;
  if(!status||!status.units)return {running:true,status:XZText('Starting…'),detail:'',decks:[],cache:''};
  const decks=[];
  for(const unit of status.units)for(const deck of unit.decks)decks.push(liveStemsDeck(unit,deck));
  return {running:true,
    status:status.units.some(unit=>unit.answering)?XZText('On. The XZ is connected.'):XZText('On. Looking for the XZ…'),
    detail:[status.note,status.search==='unavailable'?XZText('Automatic search is not available: another program on this computer uses the DJ network port. Enter the XZ address instead.'):'']
      .filter(Boolean).join(' '),
    decks,cache:XZTemplate`${status.cache.tracks} tracks kept · ${Math.round(status.cache.bytes/1048576)} MB`};
}
// What the separation engine allows on this computer (the Stems page's engine check, app.js stemEngine).
function liveStemsEngine(engine){
  if(!engine)return {ready:false,setup:false,text:XZText('Checking this computer…')};
  if(engine.supported===false)return {ready:false,setup:false,text:XZText('Separating stems needs a Windows PC or an Apple Silicon Mac. This Mac cannot separate them.')};
  if(!engine.installed){
    const gb=engine.download?Math.max(1,Math.round(engine.download/1e9*10)/10):3.8;
    return {ready:false,setup:true,text:XZTemplate`Separating needs the stems engine on this computer. It is a one-time download of about ${gb} GB, and nothing is downloaded until you confirm it.`};
  }
  return {ready:true,setup:false,text:''};
}
// What a preset can do on this computer, from live_stems_ask('plan'). Below 1.5 times playing speed the stems
// cannot stay ahead of the deck, and the page says so before anything is turned on.
function liveStemsPreset(preset){
  if(!preset.installed)return XZTemplate`${preset.name}: not set up on this computer.`;
  if(preset.speed>=1.5)return XZTemplate`${preset.name}: about ${preset.speed.toFixed(0)} times playing speed on this computer.`;
  return XZTemplate`${preset.name}: too slow on this computer to keep up with playing. Stems arrive late; the XZ plays the full track meanwhile.`;
}
if(typeof module!=='undefined')module.exports={liveStemsView,liveStemsDeck,liveStemsPreset,liveStemsEngine};
else (() => {
  const unit=$('ls-unit'),preset=$('ls-preset'),status=$('ls-status');
  let plan=null,timer=null,busy=false,last=null,engine=null;
  try{unit.value=localStorage.getItem('xz-live-stems-unit')||'';}catch{}
  function show(state){
    last=state;
    const view=liveStemsView(state),eng=liveStemsEngine(engine);
    status.textContent=view.status;
    $('ls-detail').textContent=view.detail;$('ls-detail').classList.toggle('hidden',!view.detail);
    $('ls-decks').replaceChildren(...view.decks.map(text=>Object.assign(document.createElement('p'),{className:'fine',textContent:text})));
    if(view.cache)$('ls-cache').textContent=view.cache;
    $('ls-engine').textContent=eng.text;$('ls-engine').classList.toggle('hidden',!eng.text);
    $('ls-setup').classList.toggle('hidden',!eng.setup);
    $('ls-start').disabled=busy||view.running||!eng.ready;$('ls-stop').disabled=busy||!view.running;
    unit.disabled=preset.disabled=view.running;$('ls-clear').disabled=busy||view.running;
  }
  function note(){
    const chosen=plan?.presets.find(item=>item.id===preset.value);
    $('ls-preset-note').textContent=chosen?liveStemsPreset(chosen):'';
  }
  async function loadEngine(){
    // The Stems page's own check (app.js): the same engine, the same wizard, which asks before it downloads.
    if(typeof loadStemEngine==='function'&&!stemEngine)await loadStemEngine();
    engine=typeof stemEngine!=='undefined'?stemEngine:null;
  }
  async function loadPlan(){
    try{
      plan=await invoke('live_stems_ask',{what:'plan'});
      const saved=(()=>{try{return localStorage.getItem('xz-live-stems-preset');}catch{return null;}})();
      preset.replaceChildren(...plan.presets.map(item=>Object.assign(document.createElement('option'),{value:item.id,textContent:item.name,disabled:!item.installed})));
      const installed=plan.presets.filter(item=>item.installed);
      preset.value=(installed.find(item=>item.id===saved)||installed.find(item=>item.id===plan.default_preset)||installed[0]||plan.presets[0]).id;
      if(!last?.running)$('ls-cache').textContent=XZTemplate`${plan.cache.tracks} tracks kept · ${Math.round(plan.cache.bytes/1048576)} MB`;
      note();
    }catch(error){$('ls-preset-note').textContent=String(error);}
  }
  async function poll(){
    try{show(await invoke('live_stems_status'));}catch(error){status.textContent=String(error);}
  }
  preset.onchange=()=>{try{localStorage.setItem('xz-live-stems-preset',preset.value);}catch{}note();};
  $('ls-setup').onclick=()=>{
    if(typeof openEngineWizard==='function')openEngineWizard('check',()=>window.liveStemsPage.shown(),{label:XZText('Back to live stems')});
  };
  $('ls-start').onclick=async()=>{
    busy=true;show(last);
    try{
      await invoke('live_stems_start',{units:unit.value.trim()?[unit.value.trim()]:[],search:!unit.value.trim(),presetId:preset.value});
      try{localStorage.setItem('xz-live-stems-unit',unit.value.trim());}catch{}
    }catch(error){status.textContent=String(error);}
    busy=false;await poll();
  };
  $('ls-stop').onclick=async()=>{busy=true;show(last);try{await invoke('live_stems_stop');}catch(error){status.textContent=String(error);}busy=false;await poll();};
  $('ls-clear').onclick=async()=>{
    try{await invoke('live_stems_ask',{what:'clear_cache'});await loadPlan();}catch(error){$('ls-cache').textContent=String(error);}
  };
  window.liveStemsPage={async shown(){await loadEngine();show(last);loadPlan();poll();if(!timer)timer=setInterval(poll,1000);}};
  if(invoke)poll();
})();
