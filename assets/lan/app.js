'use strict';
const $ = id => document.getElementById(id);
const T = {};
document.querySelectorAll('#t span').forEach(node => { T[node.dataset.k] = node.textContent; });
const network = $('status').textContent;
const GAMES = 'Games', IMPORT = 'ps5pcgl-import';
const E = {name:'err_name', exists:'err_exists', space:'err_space', busy:'err_busy', drive:'err_drive',
  locked:'code_locked', code:'code_wrong', unauthorized:'session_gone', add_exists:'add_exists', partial:'add_partial'};
const enc = encodeURIComponent;
const format = (key, values) => T[key].replace(/\{(\w+)\}/g, (_, k) => values[k]);
const size = n => {
  const i = Math.min(4, Math.floor(Math.log10(Math.max(1,n))/3));
  return (n/1000**i).toLocaleString(document.documentElement.lang,{maximumFractionDigits:1}) + ' ' + ['B','KB','MB','GB','TB'][i];
};
function el(tag, text, cls) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (cls) node.className = cls;
  return node;
}
function icon(name) {
  const svg = document.createElementNS('http://www.w3.org/2000/svg','svg');
  const use = document.createElementNS(svg.namespaceURI,'use');
  use.setAttribute('href','#'+name);
  svg.setAttribute('class','icon '+name);
  svg.setAttribute('aria-hidden','true');
  svg.append(use);
  return svg;
}
function message(id,text='',good=false) {
  $(id).textContent = text;
  $(id).classList.toggle('good',good);
}
let token = '', drive, tree = GAMES, dirs = [], busy = false, offset = 0, selected = [], total = 0;
const direct = () => tree === GAMES && dirs.length > 0;
try { token = sessionStorage.getItem('pcglToken') || ''; } catch {}
function remember(value) {
  token = value;
  try {
    if (value) sessionStorage.setItem('pcglToken',value);
    else sessionStorage.removeItem('pcglToken');
  } catch {}
}
async function request(path, method='GET', body) {
  try {
    const headers = token ? {'X-PCGL-Token':token} : {};
    const response = await fetch(path,{method, body, headers, cache:'no-store', credentials:'same-origin'});
    return {...await response.json(),status:response.status};
  } catch { return {status:0}; }
}
function error(response) {
  if (response.error==='unauthorized') pair(T.session_gone);
  return response.status ? T[E[response.error] || 'err_failed'] : T.err_interrupted;
}
function setBusy(value) {
  busy = value;
  $('main').setAttribute('aria-busy',String(value));
  $('upload').disabled = value || !drive?.writable;
  $('rf').disabled = value;
}
function digits() {
  const code = $('code');
  code.value = code.value.replace(/\D/g,'');
  [...$('digits').children].forEach((span,i) => {
    span.textContent = code.value[i] || '';
    span.classList.toggle('active',i===Math.min(code.value.length,5));
  });
}
$('host').textContent = location.host;
$('code').oninput = digits;
$('code').onclick = () => $('code').setSelectionRange(6,6);
function pair(note='') {
  remember('');
  drive = undefined; dirs = []; tree = GAMES;
  clearSelection();
  $('main').hidden = true;
  $('pair').hidden = false;
  $('status').textContent = network;
  $('status').parentElement.classList.remove('online');
  message('lm',note);
  $('code').value = '';
  digits();
  if (matchMedia('(pointer:fine)').matches) $('code').focus({preventScroll:true});
}
$('lf').onsubmit = async event => {
  event.preventDefault();
  const button = $('lf').querySelector('button');
  if (button.disabled) return;
  button.disabled = true;
  const r = await request('/api/login','POST',new URLSearchParams({code:$('code').value}));
  button.disabled = false;
  if (!r.token) return pair(error(r));
  remember(r.token);
  await load();
};
function renderDrives(list) {
  $('drives').replaceChildren();
  list.forEach(item => {
    const button = el('button',undefined,'volume');
    const head = el('span',undefined,'driveHead');
    head.append(icon(item.id===33?'chip':item.id>=16 && item.id<32?'usb':'drive'),item.label,icon('check'));
    const meter = el('progress');
    meter.setAttribute('aria-hidden','true');
    if (item.total) {
      meter.max = item.total;
      meter.value = item.total-item.free;
    } else meter.hidden = true;
    button.append(head,meter,el('small',item.writable?format('drive_free',{free:size(item.free),usable:size(item.usable)}):T.readonly));
    button.setAttribute('aria-pressed',String(item===drive));
    button.onclick = () => {
      if (busy || item===drive) return;
      drive = item;
      for (const other of $('drives').children) other.setAttribute('aria-pressed',String(other===button));
      openFolder(GAMES,[]);
    };
    $('drives').append(button);
  });
}
function renderImports(list) {
  const imports = $('imports');
  imports.replaceChildren();
  for (const item of list) {
    for (const [names,ftp] of [[item.imports,false],[item.ftp_imports,true]]) {
      for (const name of names) {
        const row = el('li');
        const button = el('button',T.add);
        button.disabled = !item.writable;
        button.onclick = () => add(item,name,ftp);
        row.append(el('strong',name),item.label+' · '+(ftp?'FTP':'HTTP'),button);
        imports.append(row);
      }
    }
  }
  if (!imports.childElementCount) imports.append(el('li',T.imports_none));
}
async function load() {
  if (busy) return;
  setBusy(true);
  try {
    const r = await request('/api/state');
    if (!r.status || r.error==='unauthorized') return pair(T.session_gone);
    $('pair').hidden = true; $('main').hidden = false;
    $('status').textContent = T.paired;
    $('status').parentElement.classList.add('online');
    if (!r.drives) {
      $('workspace').hidden = !drive;
      return message('problem',error(r));
    }
    const previous = drive;
    drive = r.drives.find(d=>d.id===previous?.id);
    if (!drive) {
      tree = GAMES; dirs = []; clearSelection();
      drive = r.drives[0];
    }
    message('problem',!drive?T.empty_drives:previous && previous.id!==drive.id?T.err_drive:'');
    $('workspace').hidden = !drive;
    renderDrives(r.drives);
    renderImports(r.drives);
    $('gameCount').textContent = r.games.length;
    $('games').replaceChildren(...r.games.map(x=>el('li',x.name)));
    if (!r.games.length) $('games').append(el('li',T.games_none));
    if (drive) await listFolder();
  } finally { setBusy(false); }
}
async function add(item,name,ftp) {
  if (busy) return;
  let count = '';
  if (ftp) {
    const n = prompt(T.ftp_count);
    if (n===null) return;
    if (!/^[1-9]\d{0,3}$/.test(n) || +n>8192) return message('am',T.add_partial);
    count = '&n='+n;
  }
  setBusy(true);
  const r = await request('/api/add?d='+item.id+'&f='+enc(name)+count,'POST');
  setBusy(false);
  if (r.status!==200) return message('am',error(r));
  message('am',T.added,true);
  drive = item; dirs = []; tree = GAMES; clearSelection();
  await load();
}
function transferMode() {
  const game = direct();
  $('uploadTitle').textContent = game?T.direct:T.upload;
  $('target').textContent = [drive.label,...(game?[tree,...dirs]:[IMPORT])].join(' / ');
  $('hint').textContent = !drive.writable?T.readonly:game?T.direct_hint:T.new_hint;
  $('newName').hidden = game;
  $('upload').hidden = !drive.writable;
}
async function listFolder(more=false) {
  const entries = $('entries');
  $('more').hidden = true;
  if (!more) {
    offset = 0;
    entries.replaceChildren(el('p',T.loading));
    entries.scrollTop = 0;
    $('installed').setAttribute('aria-pressed',String(tree===GAMES));
    $('staging').setAttribute('aria-pressed',String(tree===IMPORT));
    $('crumbs').replaceChildren();
    [drive.label,...dirs].forEach((name,i) => {
      const button = el('button',name);
      button.onclick = () => openFolder(tree,dirs.slice(0,i));
      if (i) $('crumbs').append(icon('next'));
      $('crumbs').append(button);
    });
    transferMode();
  }
  const r = await request('/api/list?d='+drive.id+'&t='+tree+'&p='+enc(dirs.join('/'))+'&offset='+offset);
  if (!r.entries) {
    if (r.error==='unauthorized') return pair(T.session_gone);
    entries.replaceChildren(el('p',r.error==='busy'?T.err_busy:T.err_list,'msg'));
    $('upload').hidden = true;
    return;
  }
  if (!more) entries.replaceChildren();
  r.entries.sort((a,b)=>Number(!!b.dir)-Number(!!a.dir)||a.name.localeCompare(b.name,undefined,{numeric:true}));
  for (const x of r.entries) {
    const row = el(x.dir?'button':'div',undefined,'row');
    row.append(icon(x.dir?'folder':'file'),el('span',x.name,'entryName'),el('span',x.dir?T.folder:size(x.size),'meta'));
    if (x.dir) {
      row.append(icon('next'));
      row.onclick = () => openFolder(tree,[...dirs,x.name]);
    }
    entries.append(row);
  }
  offset = r.next;
  $('more').hidden = !offset;
  if (!entries.childElementCount) entries.append(el('p',tree===GAMES&&!dirs.length?T.empty_games:T.empty));
}
async function openFolder(next,path,more=false) {
  if (busy || !drive) return;
  if (!more) {
    tree = next; dirs = path;
    clearSelection();
    message('problem');
  }
  setBusy(true);
  try { await listFolder(more); } finally { setBusy(false); }
}
$('installed').onclick = () => openFolder(GAMES,[]);
$('staging').onclick = () => openFolder(IMPORT,[]);
$('more').onclick = () => openFolder(tree,dirs,true);
$('rf').onclick = load;

function clearSelection() {
  $('files').value = $('dir').value = $('name').value = '';
  $('selected').hidden = $('progress').hidden = true;
  selected = []; total = 0;
  message('um');
}
function valid(s) {
  return !/^(?:steam-online$|loginusers\.vdf$|online-session|online\.account|online-launch|steam-host\.ready)/i.test(s) &&
    s.length>0 && s.length<=120 && /^[A-Za-z0-9 _.,'()+&!#@=~\[\]{}-]+$/.test(s) &&
    !/^[. ]|[. ]$|\.pcgl-part$/i.test(s) && !/^(con|nul|prn|aux|com[1-9]|lpt[1-9])(\.|$)/i.test(s);
}
function choose(input) {
  const files = Array.from(input.files);
  if (!files.length) return;
  const typed = $('name').value;
  clearSelection();
  if (!direct() && files.length>8192) return message('um',T.limit);
  const paths = new Set(), plan = [];
  let bad = 0, invalid;
  for (const file of files) {
    const parts = (file.webkitRelativePath || file.name).split('/');
    if (!direct() && file.webkitRelativePath) parts.shift();
    const path = (direct()?dirs.concat(parts):parts).join('/');
    if (!parts.length || !parts.every(valid) || path.split('/').length>16 || new TextEncoder().encode(path).length>=512) {
      if (bad++===0) invalid = path;
      continue;
    }
    if (paths.has(path.toLowerCase())) return message('um',T.duplicate+' '+path);
    paths.add(path.toLowerCase());
    plan.push({file,path});
  }
  if (bad) return message('um',format('upload_skipped',{count:bad})+'\n'+invalid+'\n'+T.err_name);
  selected = plan;
  total = files.reduce((n,file)=>n+file.size,0);
  if (!direct()) $('name').value = files[0].webkitRelativePath?.split('/')[0] || typed;
  $('selected').hidden = false;
  $('selection').textContent = (plan.length===1?files[0].name:format('selected',{count:plan.length}))+' · '+size(total);
}
$('clear').onclick = clearSelection;
$('pickFiles').onclick = () => $('files').click();
$('pickDir').onclick = () => $('dir').click();
$('dir').onchange = () => choose($('dir'));
$('files').onchange = () => choose($('files'));
$('pickDir').hidden = !('webkitdirectory' in $('dir'));
function sendFile(url,file,done) {
  return new Promise(resolve => {
    const xhr = new XMLHttpRequest();
    xhr.open('PUT',url);
    xhr.setRequestHeader('X-PCGL-Token',token);
    xhr.setRequestHeader('Content-Type','application/octet-stream');
    xhr.responseType = 'json';
    xhr.upload.onprogress = e => { if (total) $('progress').value = (done+e.loaded)/total; };
    xhr.onloadend = () => resolve({...xhr.response,status:xhr.status});
    xhr.send(file);
  });
}
$('send').onclick = async () => {
  if (busy || !drive) return;
  const game = direct(), name = $('name').value.trim(), id = drive.id;
  if (!selected.length) return message('um',T.err_empty);
  if (!game && (!valid(name) || /^(games|ps5steam|ps5pcgamelauncher|ps5pcgl-import|system volume information)$/i.test(name))) return message('um',T.err_name);
  if (total>drive.usable) return message('um',T.err_space);
  setBusy(true);
  message('am');
  const target = '?d='+id+(game?'':'&f='+enc(name));
  let done = 0, bytes = 0;
  try {
    if (!game) {
      const created = await request('/api/folder'+target+'&n='+selected.length,'POST');
      if (created.status!==201) return message('um',error(created));
    }
    $('progress').value = 0; $('progress').hidden = false;
    for (const {file,path} of selected) {
      message('um',format('upload_progress',{done:done+1,total:selected.length})+' · '+file.name);
      const r = await sendFile((game?'/api/game':'/api/file')+target+'&p='+enc(path),file,bytes);
      if (r.status!==201) {
        message('um',path+'\n'+error(r));
        break;
      }
      bytes += file.size;
      $('progress').value = ++done/selected.length;
    }
    if (done===selected.length) {
      clearSelection();
      message('um',format(game?'direct_done':'upload_done',{total:done}),true);
    }
  } finally { $('progress').hidden = true; setBusy(false); }
  if (token) await load();
};
// The console owns the theme. Only poll a tiny public value, never the game tree.
async function theme() {
  if (!document.hidden && !busy) {
    try {
      const r = await fetch('/theme',{cache:'no-store'});
      const value = await r.json();
      if (Number.isInteger(value)) document.documentElement.dataset.theme = value;
    } catch {}
  }
  setTimeout(theme,5000);
}
setTimeout(theme,5000);
if (token) load(); else pair();
