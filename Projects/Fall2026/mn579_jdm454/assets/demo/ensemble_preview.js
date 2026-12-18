/* ChatGPT-assisted browser playback/notation for the event tracks produced by the firmware WASM. */
window.PAIEnsemble = (() => {
  const names=["Drums","Bass","Keys","Trumpet","Trombone","Saxophone"];
  const TICKS=480, BAR=1920, CHORUS=32*BAR;
  let engine=null;
  const lib=()=>{
    if(engine) return engine;
    if(!window.PAI_ENSEMBLE_BYTES) throw Error("Ensemble model data failed to load.");
    const bytes=Uint8Array.from(atob(window.PAI_ENSEMBLE_BYTES),x=>x.charCodeAt(0));
    const closed=()=>8; // WASI EBADF: the musical generators do not perform file I/O.
    engine=new WebAssembly.Instance(new WebAssembly.Module(bytes),{
      wasi_snapshot_preview1:{fd_close:closed,fd_fdstat_get:closed,fd_seek:closed,fd_write:closed}
    }).exports;
    engine._initialize();
    return engine;
  };
  function generate({tempo,seed,form,feel,key,improv}){
    const e=lib(), count=e.ensemble_build(tempo,seed,form,feel,key,improv?1:0);
    if(count!==(improv?9:6)) throw Error("Firmware arrangement generation failed ("+count+").");
    const view=new DataView(e.memory.buffer);
    const source=Array.from({length:count},(_,track)=>{
      const start=e.ensemble_data(track), n=e.ensemble_events(track), pending=new Map(), result=[];
      for(let i=0;i<n;i++){
        const p=start+i*12, tick=view.getUint32(p,true), id=view.getUint16(p+4,true);
        const type=view.getUint8(p+6), pitch=view.getUint8(p+7), velocity=view.getUint8(p+8);
        if(type===0) pending.set(id,{start:tick,pitch,velocity});
        else if(pending.has(id)){
          const note=pending.get(id);pending.delete(id);
          if(tick>note.start) result.push({...note,duration:tick-note.start});
        }
      }
      if(pending.size || !result.length) throw Error("Incomplete note pairs in track "+(track+1)+".");
      return result.sort((a,b)=>a.start-b.start||a.pitch-b.pitch);
    });
    const sections=improv?[["Head",null],["Trumpet Solo",3],["Head",null],["Trombone Solo",4],["Head",null],["Saxophone Solo",5],["Final Head",null]]:[["Head",null]];
    const parts=Array.from({length:6},()=>[]);
    sections.forEach(([,horn],section)=>{
      for(let part=0;part<6;part++){
        const input=horn===null||part<3 ? source[part] : part===horn ? source[6+horn-3] : [];
        parts[part].push(...input.map(n=>({...n,start:n.start+section*CHORUS,part})));
      }
    });
    const events=parts.flat().sort((a,b)=>a.start-b.start||a.part-b.part);
    const resolved=e.ensemble_key();
    return {parts,events,sections,totalTicks:sections.length*CHORUS,tempo,seed,form:["AABA","ABAC","ABAB"][form],feel:e.ensemble_feel(),key:resolved>>1,mode:resolved&1};
  }

  // Standard MIDI File format 1: conductor metadata plus six instrument tracks.
  function midi(r) {
    const enc=new TextEncoder(), bytes=s=>Array.from(enc.encode(s));
    const chunk=(id,data)=>{
      const n=data.length;
      return Uint8Array.from([...bytes(id),(n>>>24)&255,(n>>>16)&255,(n>>>8)&255,n&255,...data]);
    };
    const varlen=value=>{
      const out=[value&127];
      while((value>>>=7)!==0) out.unshift((value&127)|128);
      return out;
    };
    const meta=(type,data)=>[255,type,...varlen(data.length),...data];
    const timed=(target,delta,message)=>target.push(...varlen(delta),...message);
    const title=(target,name)=>timed(target,0,meta(3,bytes(name)));
    const head=chunk("MThd",[0,1,0,7,(TICKS>>>8)&255,TICKS&255]);
    const conductor=[];
    title(conductor,"pAI Generated Ensemble");
    const tempo=Math.round(60000000/r.tempo);
    timed(conductor,0,meta(81,[(tempo>>>16)&255,(tempo>>>8)&255,tempo&255]));
    timed(conductor,0,meta(88,[4,2,24,8]));
    const fifths=(r.mode?[-3,4,-1,-6,1,-4,3,-2,5,0,-5,2]:[0,7,2,-3,4,-1,6,1,-4,3,-2,5])[r.key];
    timed(conductor,0,meta(89,[fifths&255,r.mode?1:0]));
    r.sections.forEach(([name],i)=>timed(conductor,i?CHORUS:0,meta(6,bytes(name))));
    timed(conductor,r.totalTicks-(r.sections.length-1)*CHORUS,meta(47,[]));
    const scoreOrder=[5,3,4,1,2,0]; // Saxophone, trumpet, trombone, bass, piano, drums.
    const programs=[null,32,0,56,57,65];
    const parts=scoreOrder.map((i,position)=>{
      const notes=r.parts[i];
      const data=[], channel=i===0?9:position;
      title(data,i===2?"Piano":names[i]);
      if(programs[i]!==null) timed(data,0,[192|channel,programs[i]]);
      const events=notes.flatMap(n=>[
        [n.start,1,n.pitch,Math.max(1,Math.min(127,n.velocity))],
        [n.start+n.duration,0,n.pitch,0]
      ]);
      // Release prior notes before a repeated attack at the same tick.
      events.sort((a,b)=>a[0]-b[0]||a[1]-b[1]||a[2]-b[2]);
      let last=0;
      for(const [tick,on,pitch,vel] of events){
        timed(data,tick-last,[(on?144:128)|channel,pitch,vel]);
        last=tick;
      }
      timed(data,r.totalTicks-last,meta(47,[]));
      return chunk("MTrk",data);
    });
    const chunks=[head,chunk("MTrk",conductor),...parts];
    const file=new Uint8Array(chunks.reduce((size,c)=>size+c.length,0));
    let offset=0;
    for(const c of chunks){file.set(c,offset);offset+=c.length;}
    return file;
  }

  function player(audio, bus) {
    let noise=null;
    const voice=(note,when,length,output=bus)=>{
      const part=note.part, vol=Math.max(.1,note.velocity/127);
      const envelope=audio.createGain(), filter=audio.createBiquadFilter();
      let src,lengthSec=length, amp,attack=.012, release=.045;
      if(part===0){
        const kick=note.pitch===36, cymbal=note.pitch===51, hat=note.pitch===42;
        lengthSec=kick?.14:cymbal?.13:hat?.072:.092;
        amp=kick?.34:cymbal?.08:.14;
        attack=.003;release=lengthSec*.75;
        if(kick){
          src=audio.createOscillator();src.type="sine";
          src.frequency.setValueAtTime(125,when);src.frequency.exponentialRampToValueAtTime(42,when+lengthSec);
          filter.type="lowpass";filter.frequency.value=900;
        }else{
          if(!noise){
            noise=audio.createBuffer(1,Math.ceil(audio.sampleRate*.20),audio.sampleRate);
            const data=noise.getChannelData(0);
            for(let k=0;k<data.length;k++) data[k]=Math.random()*2-1;
          }
          src=audio.createBufferSource();src.buffer=noise;
          filter.type=cymbal||hat?"highpass":"bandpass";filter.frequency.value=cymbal?5000:hat?7000:1800;
        }
      }else{
        src=audio.createOscillator();src.type=["","triangle","triangle","sawtooth","sawtooth","square"][part];
        const f=440*2**((note.pitch-69)/12);
        src.frequency.value=f;
        filter.type="lowpass";
        filter.frequency.value=Math.min(4400,f*[0,3,6,7,5,4][part]+[0,250,330,210,155,180][part]);
        amp=[0,.31,.14,.105,.109,.084][part];
        if(part===2){release=.058;attack=.007;}
      }
      const on=when,off=when+lengthSec,edge=Math.min(attack,lengthSec*.22), tail=Math.min(release,lengthSec*.65);
      envelope.gain.setValueAtTime(0,on);
      envelope.gain.linearRampToValueAtTime(amp*vol,on+edge);
      envelope.gain.linearRampToValueAtTime(amp*vol*(part<=2?.25:.66),Math.max(on+edge,off-tail));
      envelope.gain.linearRampToValueAtTime(0,off);
      src.connect(filter).connect(envelope).connect(output);
      src.addEventListener("ended",()=>{src.disconnect();filter.disconnect();envelope.disconnect();},{once:true});
      src.start(on);src.stop(off+.005);
      return src;
    };
    return {voice};
  }
  return {generate,midi,player,names,BAR,CHORUS,TICKS};
})();