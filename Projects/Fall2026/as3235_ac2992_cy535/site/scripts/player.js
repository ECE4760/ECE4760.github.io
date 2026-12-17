/* Generated with ChatGPT for DrumPad. See Section 4.8. */
const keys = '1234qwerasdfzxcv';
const labels = ['Kick','Snare','Closed hat','Open hat','Clap','Low tom','High tom','Crash','Piano','Guitar','Sax','Volume','Loop 1','Loop 2','Loop 3','Loop 4'];
const notes = 'C4 C♯4 D4 D♯4 E4 F4 F♯4 G4 G♯4 A4 A♯4 B4 C5'.split(' ');
const steps = [4871,5161,5468,5793,6137,6502,6889,7298,7732,8192,8679,9195,9742];
const slider = document.querySelector('#pitch');
slider.oninput = () => document.querySelector('#note').value = notes[slider.value];
const tracks = Array.from({length:4},()=>({state:'idle',events:[]}));
const voices = [];
let audio, gain, buffers, volume = 2;
function startAudio(){
  if(!audio){
    audio = new AudioContext();
    gain = audio.createGain();
    gain.gain.value = volume/8;
    gain.connect(audio.destination);
    buffers = pcm.map(encoded=>{
      const samples = new Int16Array(Uint8Array.from(atob(encoded), c=>c.charCodeAt(0)).buffer);
      const buffer = audio.createBuffer(1,samples.length,50000);
      buffer.copyToChannel(Float32Array.from(samples,x=>x/2048),0);
      return buffer;
    });
  }
  if(audio.state==='suspended') audio.resume();
}
function sound(id,rate){
  voices[id]?.stop();
  const source = audio.createBufferSource();
  voices[id] = source;
  source.buffer = buffers[id];
  source.playbackRate.value = rate;
  source.connect(gain);
  source.start();
  const pad = pads[id];
  pad.classList.add('hit');
  clearTimeout(pad.light);
  pad.light = setTimeout(()=>pad.classList.remove('hit'),110);
}
function display(id){
  const pad = pads[id];
  const track = tracks[id-12];
  let title = labels[id];
  if(id===11) title += ' '+volume;
  if(track){
    pad.className = track.state;
    if(track.state==='recording') title += ' · Rec '+track.events.length;
    if(track.state==='playing') title += ' · Play';
  }
  pad.innerHTML = '<i>'+keys[id].toUpperCase()+'</i>'+title;
}
function press(id){
  startAudio();
  const now = performance.now();
  if(id<11){
    const rate = id<8 ? 1 : steps[slider.value]/4096;
    sound(id,rate);
    tracks.forEach((track,i)=>{
      if(track.state==='recording' && track.events.length<20){
        track.events.push({id,rate,time:now-track.start});
        display(i+12);
      }
    });
  } else if(id===11){
    volume = (volume+1)%5;
    gain.gain.value = volume/8;
  } else {
    const track = tracks[id-12];
    if(track.state==='idle'){
      Object.assign(track,{state:'recording',start:now,events:[]});
    } else if(track.state==='recording' && track.events.length){
      Object.assign(track,{state:'playing',duration:Math.max(1,now-track.start),start:now,next:0});
    } else track.state='idle';
  }
  display(id);
}
const pads = labels.map((label,id)=>{
  const pad = document.createElement('button');
  pad.onclick = ()=>press(id);
  document.querySelector('#pads').append(pad);
  return pad;
});
pads.forEach((_,i)=>display(i));
document.addEventListener('keydown',event=>{
  if(event.repeat || event.ctrlKey || event.metaKey || event.altKey) return;
  const id = keys.indexOf(event.key.toLowerCase());
  if(id>=0) press(id);
});
setInterval(()=>{
  const now = performance.now();
  for(const track of tracks){
    if(track.state!=='playing') continue;
    const skipped = Math.floor((now-track.start)/track.duration);
    if(skipped>1) track.start += (skipped-1)*track.duration;
    while(track.events[track.next].time<=now-track.start){
      const event = track.events[track.next++];
      sound(event.id,event.rate);
      if(track.next===track.events.length){
        track.next=0;
        track.start+=track.duration;
      }
    }
  }
},5);

document.querySelector('#resetall').onclick=()=>{
  voices.forEach(v=>v.stop());
  tracks.forEach(t=>Object.assign(t,{state:'idle',events:[]}));
  volume=2;
  if(gain) gain.gain.value=volume/8;
  slider.value=0;slider.oninput();
  pads.forEach((p,i)=>{clearTimeout(p.light);p.classList.remove('hit');display(i)});
};
