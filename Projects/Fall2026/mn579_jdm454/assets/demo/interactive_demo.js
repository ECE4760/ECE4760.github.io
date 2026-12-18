(() => {
  "use strict";
  const root = document.querySelector("#pai-demo");
  if (!root) return;
  const $ = (id) => root.querySelector("#pd-" + id);
  const TICKS = 480, BAR = 4 * TICKS, BARS = 32;
  const pitches = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
  const instruments = [
    ["Drums","DRUMS",.50],["Bass","BASS",.19],["Keys","KEYS",.50],
    ["Trumpet","TPT",.50],["Trombone","TBN",.33],["Saxophone","SAX",.50]
  ];
  pitches.forEach((name, pitch) => ["major","minor"].forEach((mode,m) => {
    $("key").add(new Option(name+" "+mode, pitch*2+m));
  }));
  // Gain, mute and solo act on browser-only channel buses. Pan is visual.
  const mixerRows = [];
  let activeSolo = null, preset = null;
  const mixerFeedback = text => { $("mix-feedback").textContent = text; };
  const setPressed = (button, state) => button.setAttribute("aria-pressed", String(state));
  const isMuted=(row,i)=>activeSolo===null ? row.manualMute : i!==activeSolo;
  const channelLevel=(row,i)=>isMuted(row,i) ? 0 : Number(row.gain.value)/row.defaultGain;
  function applyChannel(row,i){
    if(playing){
      playing.channels[i].gain.setTargetAtTime(channelLevel(row,i),audio.currentTime,.012);
    }
  }
  function renderMutes() {
    mixerRows.forEach((row,i)=>{
      const muted=isMuted(row,i);
      setPressed(row.mute,muted);
      setPressed(row.solo,i===activeSolo);
      row.channel.toggleAttribute("data-muted",muted);
      applyChannel(row,i);
    });
  }
  function renderMixer(row) {
    const gain=Number(row.gain.value), pan=Number(row.pan.value);
    row.gain.style.setProperty("--gain",(100*gain)+"%");
    row.gainValue.textContent=gain.toFixed(2);
    const rad=pan*1.35*Math.PI/180;
    const x=(13+10*Math.sin(rad)).toFixed(2), y=(13-10*Math.cos(rad)).toFixed(2);
    row.arc.setAttribute("d",pan ? "M13 3 A10 10 0 0 "+(pan>0?1:0)+" "+x+" "+y : "");
    row.pointer.setAttribute("transform","rotate("+(pan*1.35)+" 13 13)");
    row.panValue.textContent=pan===0 ? "C" : Math.abs(pan)+(pan<0?"L":"R");
    row.pan.setAttribute("aria-valuetext",pan===0?"Center":Math.abs(pan)+(pan<0?" left":" right"));
  }
  function enablePanDrag(row) {
    let drag=null;
    row.pan.addEventListener("pointerdown",event=>{
      if(event.button!==0 || drag) return;
      event.preventDefault();
      row.pan.focus({preventScroll:true});
      row.pan.setPointerCapture(event.pointerId);
      drag={id:event.pointerId,x:event.clientX,y:event.clientY,initial:Number(row.pan.value),axis:null};
    });
    row.pan.addEventListener("pointermove",event=>{
      if(!drag || drag.id!==event.pointerId) return;
      const dx=event.clientX-drag.x, dy=drag.y-event.clientY;
      if(!drag.axis && Math.max(Math.abs(dx),Math.abs(dy))>=4) drag.axis=Math.abs(dx)>=Math.abs(dy)?"x":"y";
      if(!drag.axis) return;
      const delta=drag.axis==="x"?dx:dy;
      row.pan.value=Math.max(-100,Math.min(100,Math.round(drag.initial+delta*.65)));
      renderMixer(row);
    });
    for(const name of ["pointerup","pointercancel","lostpointercapture"]) row.pan.addEventListener(name,event=>{
      if(drag?.id===event.pointerId) drag=null;
    });
    row.pan.addEventListener("dblclick",event=>{event.preventDefault();row.pan.value=0;renderMixer(row);});
  }
  const badges=instruments.map(([name,abbr,gain],index)=>{
    const badge=document.createElement("span");badge.textContent=abbr;$("agents").append(badge);
    const channel=document.createElement("div");channel.className="pai-channel";
    channel.innerHTML="<b>"+name+"</b><label class='pai-gain'><input type='range' min='0' max='1' step='.01' value='"+gain+"' aria-label='"+name+" gain' aria-describedby='pd-mix-note'><output></output></label><label class='pai-pan' title='Drag to pan; double-click to center'><svg viewBox='0 0 26 26' aria-hidden='true'><path class='pai-pan-track' d='M5.93 20.07 A10 10 0 1 1 20.07 20.07'/><path class='pai-pan-arc'/><circle cx='13' cy='13' r='7' fill='#383838' stroke='#656565' stroke-width='.6'/><path class='pai-pan-pointer' d='M13 4.7v-1.3' stroke='#ececec' stroke-width='1.1' stroke-linecap='round'/></svg><span aria-hidden='true'></span><input type='range' min='-100' max='100' step='1' value='0' aria-label='"+name+" pan' aria-describedby='pd-mix-note'></label><button type='button' class='pai-mute' aria-pressed='false' aria-label='Mute "+name+"'>M</button><button type='button' class='pai-solo' aria-pressed='false' aria-label='Solo "+name+"'>S</button>";
    $("channels").append(channel);
    const row={channel,gain:channel.querySelector(".pai-gain input"),gainValue:channel.querySelector("output"),pan:channel.querySelector(".pai-pan input"),panValue:channel.querySelector(".pai-pan span"),arc:channel.querySelector(".pai-pan-arc"),pointer:channel.querySelector(".pai-pan-pointer"),mute:channel.querySelector(".pai-mute"),solo:channel.querySelector(".pai-solo"),defaultGain:gain,manualMute:false};
    row.gain.addEventListener("input",()=>{renderMixer(row);applyChannel(row,index);});
    row.pan.addEventListener("input",()=>renderMixer(row));
    enablePanDrag(row);
    row.mute.addEventListener("click",()=>{
      activeSolo=null;
      row.manualMute=!row.manualMute;
      renderMutes();
    });
    row.solo.addEventListener("click",()=>{
      activeSolo=activeSolo===index ? null : index;
      renderMutes();
      mixerFeedback(activeSolo===null ? "Solo cleared. Previous mute settings restored." : name+" soloed; other browser channels muted.");
    });
    mixerRows.push(row);renderMixer(row);
    return badge;
  });
  $("reset-levels").addEventListener("click",()=>{
    activeSolo=null;
    for(const row of mixerRows){row.gain.value=row.defaultGain;row.pan.value=0;row.manualMute=false;renderMixer(row);}
    renderMutes();mixerFeedback("Preview levels reset.");
  });
  $("unmute-all").addEventListener("click",()=>{
    activeSolo=null;
    for(const row of mixerRows) row.manualMute=false;
    renderMutes();mixerFeedback("All browser channels unmuted.");
  });
  $("copy-preset").addEventListener("click",()=>{
    preset={solo:activeSolo,rows:mixerRows.map(row=>[row.gain.value,row.pan.value,row.manualMute])};
    $("paste-preset").disabled=false;mixerFeedback("Mixer preset copied within this demo.");
  });
  $("paste-preset").addEventListener("click",()=>{
    if(!preset) return;
    activeSolo=preset.solo;
    mixerRows.forEach((row,i)=>{const [gain,pan,mute]=preset.rows[i];row.gain.value=gain;row.pan.value=pan;row.manualMute=mute;renderMixer(row);});
    renderMutes();mixerFeedback("Mixer preset restored.");
  });

  let connected=false, monitoring=false, busy=false, generated=null, guide=true;
  let audio=null, playing=null, animation=0, downloadUrl=null;
  let chart=null, chartSection=-1, chartPart=-1, currentTick=0;
  const ensemble=window.PAIEnsemble;
  ["Drums","Bass","Keys","Trumpet","Trombone","Saxophone"].forEach((name,i)=>$("score-part").add(new Option(name,i)));
  $("score-part").value="3";
  $("score-part").addEventListener("change",()=>{if(generated) setTime(currentTick);});
  const say = (message) => { $("status").textContent = message; };
  const modalSteps = [
    ["link","Select Connect audio to attach the simulated pAI Stereo device."],
    ["link","Select Monitor speakers to enable browser sound. No microphone permission is used."],
    ["performance","Choose tempo, seed, form, feel, and key. Then select Generate to build the ensemble."],
    ["performance","The ensemble is ready. Select Start to hear it and watch the playhead below."],
    ["result","Follow the playhead, or download the MIDI and open it in MuseScore."]
  ];
  function display() {
    $("connect").textContent = connected ? "Disconnect" : "Connect audio";
    $("conductor").textContent = connected ? "Conductor connected" : "Conductor disconnected";
    $("audio-connection").textContent = connected ? "Audio connected" : "Audio disconnected";
    $("conductor").toggleAttribute("data-connected",connected);
    $("audio-connection").toggleAttribute("data-connected",connected);
    $("input").disabled = connected;
    $("refresh").disabled = connected || busy;
    $("stream").textContent = playing ? "Playing" : connected ? "Ready" : "Inactive";
    $("device-state").textContent = !connected ? "OFFLINE" : busy ? "WORKING" : playing ? "PLAYING" : generated ? "READY" : "IDLE";
    $("connect").disabled = busy;
    $("monitor").textContent = monitoring ? "Mute speakers" : "Monitor speakers";
    $("monitor").disabled = !connected || busy;
    $("monitor").setAttribute("aria-pressed", String(monitoring));
    $("params").disabled = !monitoring || busy || !!playing;
    $("generate").disabled = !monitoring || busy || !!playing;
    $("start").disabled = !monitoring || !generated || busy || !!playing;
    $("stop").disabled = !playing;
    $("reset").disabled = !generated || busy;
    $("guide").hidden = !guide;
    $("tour").textContent = guide ? "Hide guide" : "Show guide";
    $("tour").setAttribute("aria-expanded", String(guide));
    const stage = !connected ? 0 : !monitoring ? 1 : !generated ? 2 : generated.started ? 4 : 3;
    $("guide-step").textContent = "Step "+(stage+1)+" of "+modalSteps.length;
    $("guide-text").textContent = modalSteps[stage][1];
    root.querySelectorAll("[data-guide]").forEach(p => p.removeAttribute("data-guide"));
    if (guide) $(modalSteps[stage][0]).setAttribute("data-guide","");
    badges.forEach(b=>{
      b.dataset.state = !connected ? "off" : generated ? "ready" : "connected";
      b.title = generated ? "Simulated ready" : "Not playing";
    });
    if(playing) setTime(currentTick);
  }
  function setTime(tick) {
    if(!generated) return;
    currentTick=tick;
    const scope=Math.min(generated.sections.length-1,Math.floor(tick/(BARS*BAR)));
    const part=Number($("score-part").value);
    if(!chart || chartSection!==scope || chartPart!==part) showScore(generated,part,scope);
    const pos=Math.min(BARS*BAR,tick-scope*BARS*BAR), bar=Math.min(BARS-1,Math.floor(pos/BAR)), index=Math.floor(bar/8), local=pos-index*8*BAR;
    const x=30+local/(8*BAR)*698;
    for(let i=0;i<chart.length;i++){
      chart[i].cursor.setAttribute("visibility",i===index?"visible":"hidden");
      if(i===index) for(const a of ["x1","x2"]) chart[i].cursor.setAttribute(a,x.toFixed(2));
      chart[i].notes.forEach(({el,n})=>el.classList.toggle("is-playing",n.start<=tick && tick<n.start+n.duration));
    }
    $("progress").value=pos/BAR;
    const [label,solo]=generated.sections[scope];
    $("section").textContent=label+" · "+generated.form[Math.floor(bar/8)]+" · Bar "+(bar+1)+" of "+BARS;
    if(playing) badges.forEach((b,i)=>{
      const state=i===solo?"solo":solo===null||i<3?"playing":"off";
      if(b.dataset.state!==state) b.dataset.state=state;
    });
  }
  function stop(message, finish=false) {
    if (animation) cancelAnimationFrame(animation);
    animation=0;
    if(playing){
      const session=playing; playing=null;
      if (session.timer!==null) clearInterval(session.timer);
      session.channels.forEach(node=>node.disconnect());
      session.bus.disconnect();session.analyser.disconnect();
      session.voices.forEach(node=>{try{node.stop();}catch{}});
    }
    if(generated) setTime(finish ? generated.totalTicks : 0);
    showLevel(0, finish && generated ? generated.totalTicks : 0);
    if(message) say(message);
    display();
  }
  function clearArrangement() {
    stop();
    generated=null; chart=null; chartSection=-1; chartPart=-1; currentTick=0;
    $("result").hidden=true; $("score").replaceChildren(); $("arrangement").textContent="";
    $("section").textContent="No performance"; $("progress").value=0;
    if(downloadUrl){URL.revokeObjectURL(downloadUrl); downloadUrl=null;}
    $("download").removeAttribute("href");
  }
  async function setupAudio(){
    const Type=window.AudioContext||window.webkitAudioContext;
    if (!Type) throw Error("Web Audio is unavailable in this browser.");
    audio ||= new Type();
    await audio.resume();
    $("audio-format").textContent = (audio.sampleRate/1000).toLocaleString()+" kHz · Browser PCM · Ensemble preview";
    if (audio.state!=="running") throw Error("The browser blocked audio. Select Monitor speakers again.");
  }
   const node=(svg,tag,attrs)=>{
    const e=document.createElementNS("http://www.w3.org/2000/svg",tag);
    for(const [k,v] of Object.entries(attrs)) e.setAttribute(k,v);
    svg.append(e); return e;
  };
  function explainPart(part,sections,section){
    const rhythm=[
      "Drums use seeded groove rules, not a trained model. Straight or swing feel sets the ride timing; rules place the hi-hat, kick, and snare, including fills at section endings.",
      "The walking bass follows the generated chord progression one note per beat. It favors roots and fifths, then uses passing notes and semitone approaches to lead into a new chord.",
      "The trained piano comping model chooses the gaps between chord attacks. The current chord determines the notes played at each attack, so the rhythm is learned and the voicing follows the harmony."
    ];
    if(part<3) return rhythm[part];
    const [label,solo]=sections[section];
    if(solo!==null){
      if(part!==solo) return "This horn sits out during the "+label.toLowerCase()+". The drums, bass, and keys continue to accompany the soloist.";
      const quotes=["once every five notes","once every seven notes","twice every six notes"];
      return "This horn uses the same melody and rhythm models as the head to generate a new line over the shared chords. It uses its own pitch range and quotes pitches from the head "+quotes[part-3]+".";
    }
    if(sections.length>1) return "With improvisation enabled, the horns double the generated head rather than voicing it in harmony. This part moves the melody by octaves as needed to fit its range.";
    if(part===3) return "Trumpet carries the head, whose pitches and timing come from the trained melody and rhythm models. The line shifts by octaves as needed to fit the trumpet’s range.";
    if(part===4) return "Trombone supplies a lower harmony voice. It aims for a fifth below the saxophone, favoring playable chord tones and smooth movement over a fixed interval.";
    return "Saxophone supplies the upper harmony voice beneath the trumpet. It aims for a major third below the melody but chooses among playable chord tones, favoring smooth movement over a fixed shift.";
  }
  function showScore(result,part,section){
    $("result").hidden=false; $("score").replaceChildren();
    const first=section*BARS*BAR,last=first+BARS*BAR;
    const subset=result.parts[part].filter(n=>n.start<last && n.start+n.duration>first);
    const low=subset.length?Math.min(...subset.map(n=>n.pitch))-1:59;
    const high=subset.length?Math.max(...subset.map(n=>n.pitch))+1:73;
    chartSection=section;chartPart=part;
    $("part-description").textContent=explainPart(part,result.sections,section);
    $("score-section").textContent=result.sections[section][0]+" · "+ensemble.names[part]+(subset.length?"":" · Rests throughout this chorus");
    chart=Array.from({length:4},(_,row)=>{
      const start=first+row*8*BAR,end=start+8*BAR;
      const svg=node($("score"),"svg",{viewBox:"0 0 740 80",role:"img","aria-label":ensemble.names[part]+", bars "+(row*8+1)+" through "+(row*8+8)});
      const x=t=>30+698*(t-start)/(8*BAR);
      for(let b=0;b<=8;b++){
        const bx=x(start+b*BAR);
        node(svg,"line",{x1:bx,y1:14,x2:bx,y2:75,class:"pai-barline"});
        if(b<8) node(svg,"text",{x:bx+3,y:10,class:"pai-bar-label"}).textContent=row*8+b+1;
      }
      for(let n=12*Math.ceil(low/12);n<high;n+=12){
        const y=70-52*(n-low)/(high-low);
        node(svg,"line",{x1:30,y1:y,x2:728,y2:y,class:"pai-pitch-line"});
      }
      const notes=subset.filter(n=>n.start<end && n.start+n.duration>start).map(n=>{
        const l=x(Math.max(start,n.start)),r=x(Math.min(end,n.start+n.duration));
        const y=70-52*(n.pitch-low)/(high-low);
        const el=node(svg,"rect",{x:l,y,width:Math.max(1,r-l-.7),height:3.8,rx:1.5,class:"pai-note"});
        return {n,el};
      });
      const cursor=node(svg,"line",{x1:30,y1:14,x2:30,y2:76,class:"pai-cursor",visibility:row===0?"visible":"hidden"});
      return {cursor,notes};
    });
  }
  function showLevel(peak,tick){
    const db=peak>0 ? Math.round(20*Math.log10(peak))+" dBFS" : "−∞ dBFS";
    for(const side of ["l","r"]){
      $("level-"+side).value=peak;
      $("db-"+side).textContent=db;
    }
    const seconds=generated?tick*60/(generated.tempo*TICKS):0;
    $("elapsed").textContent=seconds.toFixed(1)+" s";
    $("frames").textContent=Math.floor(seconds*(audio?.sampleRate||0)).toLocaleString();
  }
  $("refresh").addEventListener("click",()=>say("pAI Stereo is available as a simulated device."));
  $("volume").addEventListener("input",()=>{
    $("volume-value").textContent=$("volume").value+"%";
    if(playing) playing.bus.gain.setTargetAtTime(.24*Number($("volume").value)/100,audio.currentTime,.03);
  });
  $("connect").addEventListener("click",()=>{
    if(connected){connected=false; monitoring=false; clearArrangement(); say("Disconnected.");}
    else {connected=true; say("pAI Stereo connected (simulated).");}
    display();
  });
  $("monitor").addEventListener("click",async()=>{
    if(monitoring){monitoring=false; stop("Speaker monitoring muted."); return;}
    busy=true; display();
    try{await setupAudio(); monitoring=true; say(generated?"Speakers ready. Select Start.":"Speakers ready. Choose settings and generate.");}
    catch(error){say(error.message);}
    finally{busy=false;display();}
  });
  $("form").addEventListener("submit",async e=>{
    e.preventDefault(); if(!monitoring||busy||playing) return;
    clearArrangement(); busy=true; display(); say("Generating the ensemble with the firmware models…");
    try {
      const tempo=Number($("tempo").value), form=Number($("form-choice").value), seed=Number($("seed").value)||((crypto.getRandomValues(new Uint32Array(1))[0]%2147483647)+1);
      if(!ensemble) throw Error("The ensemble generator script did not load.");
      generated=ensemble.generate({tempo,seed,form,feel:Number($("feel").value),key:Number($("key").value),improv:$("improv").value==="1"});
      generated.started=false;
      const summary=pitches[generated.key]+" "+(generated.mode===1?"minor":"major")+" · "+generated.form+" · "+["Auto","Straight","Swing"][generated.feel]+" · "+tempo+" BPM · seed "+seed;
      $("arrangement").textContent=summary;
      $("score-info").textContent=summary+" · Six parts · "+generated.totalTicks/BAR+" bars";
      downloadUrl=URL.createObjectURL(new Blob([ensemble.midi(generated)],{type:"audio/midi"}));
      $("download").href=downloadUrl;
      $("download").download="pAI-ensemble-"+seed+".mid";
      setTime(0);say("Ready. Select Start to hear the generated ensemble.");
    }catch(error){clearArrangement();say("Could not generate: "+error.message);}
    finally{busy=false;display();}
  });

  $("start").addEventListener("click",async()=>{
    if(!generated||!monitoring||busy||playing) return;
    busy=true;display();
    try{
      await setupAudio();
      const start=audio.currentTime+.085, secondsPerTick=60/(generated.tempo*TICKS);
      const bus=audio.createGain();bus.gain.value=.24*Number($("volume").value)/100;
      const analyser=audio.createAnalyser();analyser.fftSize=256;bus.connect(analyser).connect(audio.destination);
      const player=ensemble.player(audio,bus);
      const channels=mixerRows.map((row,i)=>{
        const node=audio.createGain();
        node.gain.value=channelLevel(row,i);
        node.connect(bus);
        return node;
      });
      const session={bus,channels,analyser,scope:new Float32Array(analyser.fftSize),voices:new Set(),start,secondsPerTick,next:0,timer:null};
      playing=session;
      const schedule=()=>{
        if(playing!==session) return;
        try{
          const now=audio.currentTime, until=now+.50;
          while(session.next<generated.events.length){
            const n=generated.events[session.next], due=start+n.start*secondsPerTick;
            if(due>until) break;
            session.next++;
            if(due<now-.14) continue;
            const osc=player.voice(n,Math.max(due,now+.003),n.duration*secondsPerTick,session.channels[n.part]);
            session.voices.add(osc);osc.addEventListener("ended",()=>session.voices.delete(osc),{once:true});
          }
        }catch(error){stop("Could not schedule playback: "+error.message);}
      };
      schedule();
      if(playing!==session) return;
      session.timer=setInterval(schedule,60);
      generated.started=true;
      say("Playing the generated ensemble through browser speakers.");
      let lastPaint=-1;
      const draw=()=>{
        if(playing!==session) return;
        const tick=Math.max(0,(audio.currentTime-start)/secondsPerTick);
        if(tick>=generated.totalTicks){stop("Playback complete.",true);return;}
        if(tick-lastPaint>=16 || lastPaint<0){
          lastPaint=tick;setTime(tick);
          session.analyser.getFloatTimeDomainData(session.scope);
          let peak=0;for(const value of session.scope) peak=Math.max(peak,Math.abs(value));
          showLevel(peak,tick);
        }
        animation=requestAnimationFrame(draw);
      };
      draw();
    }catch(error){stop("Could not start playback: "+error.message);}
    finally{busy=false;display();}
  });
  $("stop").addEventListener("click",()=>stop("Stopped. Select Start to replay this arrangement."));
  $("reset").addEventListener("click",()=>{clearArrangement();say("Ready for a new arrangement.");display();});
  $("params").addEventListener("input",()=>{
    if(generated && !playing){clearArrangement();say("Settings changed. Generate a new arrangement.");display();}
  });
  $("tour").addEventListener("click",()=>{guide=!guide;display();});
  window.addEventListener("pagehide",()=>{stop();if(downloadUrl) URL.revokeObjectURL(downloadUrl);});
  display();
})();