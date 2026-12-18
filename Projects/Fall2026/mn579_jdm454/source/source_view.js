"use strict";
(function(){
  const code=document.querySelector(".source-pre code");
  if(!code)return;
  const lang=code.dataset.lang;
  const raw=code.textContent.replace(/\r\n?/g,"\n");
  // Keep the unmodified text available when JS is disabled. Highlight only text,
  // never insert repository content as HTML or execute it.
  const lexer = /\/\*[\s\S]*?\*\/|\/\/[^\n]*|^[\t ]*#[\t ]*[A-Za-z_]\w*|#[^\n]*|;[^\n]*|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\b(?:0[xX][0-9A-Fa-f]+|\d+(?:\.\d+)?)(?:[uUlLfF]*)\b|\b[A-Za-z_]\w*/gm;
  const lexers = {
    c: /\/\*[\s\S]*?\*\/|\/\/[^\n]*|^[\t ]*#[\t ]*[A-Za-z_]\w*|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\b(?:0[xX][0-9A-Fa-f]+|\d+(?:\.\d+)?)[uUlLfF]*\b|\b[A-Za-z_]\w*/gm,
    pio: /;[^\n]*|"(?:\\.|[^"\\\n])*"|\b(?:0[xX][0-9A-Fa-f]+|\d+)\b|\b[A-Za-z_]\w*/g,
    python: /#[^\n]*|"""[\s\S]*?"""|'''[\s\S]*?'''|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\b(?:0[xX][0-9A-Fa-f]+|\d+(?:\.\d+)?)\b|\b[A-Za-z_]\w*/g
  };
  const controls=/^(?:if|else|elif|for|while|return|continue|break|switch|case|default|goto|do|try|except|finally|raise|yield|with|match)$/;
  const types=/^(?:void|bool|char|short|int|long|float|double|signed|unsigned|size_t|u?int(?:8|16|32|64)_t)$/;
  const keywords=/^(?:const|static|extern|inline|volatile|typedef|struct|enum|union|sizeof|def|class|lambda|import|from|as|in|is|and|or|not|mov|jmp|set|wait|in|out|push|pull|nop)$/;
  const constant=/^(?:true|false|NULL|None|True|False|[A-Z][A-Z0-9_]+)$/;
  const frag=document.createDocumentFragment();
  let lineNo=0, line;
  function beginLine(){
    line=document.createElement("span");
    line.className="source-line";
    line.id="L"+(++lineNo);
    line.dataset.line=String(lineNo);
    frag.append(line);
  }
  function put(text,kind){
    const pieces=text.split("\n");
    for(let i=0;i<pieces.length;i++){
      if(i){frag.append(document.createTextNode("\n"));beginLine();}
      if(!pieces[i])continue;
      if(!kind){line.append(document.createTextNode(pieces[i]));continue;}
      const span=document.createElement("span");
      span.className="tok-"+kind; span.textContent=pieces[i]; line.append(span);
    }
  }
  const kind=(word,end)=>{
    if(/^(?:\/\/|\/\*|;)/.test(word)||(lang!=="c"&&word.startsWith("#")))return "comment";
    if(/^\s*#/.test(word)||keywords.test(word))return "keyword";
    if(/^['"]/.test(word))return "string";
    if(/^\d/.test(word))return "number";
    if(controls.test(word))return "control";
    if(types.test(word))return "type";
    if(constant.test(word))return "constant";
    if(/^[\t ]*\(/.test(raw.slice(end,end+30)))return "function";
    return "";
  };
  beginLine();
  let cursor=0;
  for(const hit of raw.matchAll(lexers[lang]||lexer)){
    put(raw.slice(cursor,hit.index));
    cursor=hit.index+hit[0].length;
    put(hit[0],kind(hit[0],cursor));
  }
  put(raw.slice(cursor));
  const last=frag.lastChild;
  if(last?.className==="source-line"&&!last.textContent&&raw.endsWith("\n"))last.remove();
  code.replaceChildren(frag);
  function centerLinkedLine(){
    if(!/^#L\d+$/.test(location.hash))return;
    const target=document.getElementById(location.hash.slice(1));
    if(!target?.classList.contains("source-line"))return;
    requestAnimationFrame(() => target.scrollIntoView({block:"center",inline:"nearest",behavior:"instant"}));
  }
  if(document.readyState==="complete")centerLinkedLine();
  else window.addEventListener("load",centerLinkedLine,{once:true});
  window.addEventListener("hashchange",centerLinkedLine);
})();
