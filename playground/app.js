'use strict';
const host = document.querySelector('sq-playground');
const root = host ? host.shadowRoot : document;
const byId = id => root.getElementById(id);
const project = byId('project'), preset = byId('preset'), tabs = byId('tabs');
const source = byId('source'), query = byId('query'), run = byId('run');
const output = byId('output'), timing = byId('timing'), copy = byId('copy-output');
const dialog = byId('dialog');
const drafts = new Map();
let sample, draft, filename, worker, workerURL, timeout, version = 0;
const label = item => item.language + ' · ' + item.title;
for (const item of data.projects) project.add(new Option(label(item)));
if (navigator.platform.includes('Mac')) byId('shortcut').textContent = '⌘ + Enter';

function append(parent, tag, text, className) {
  const el = document.createElement(tag);
  el.textContent = text;
  if (className) el.className = className;
  parent.append(el);
  return el;
}

// Highlight a non-interactive copy. The native textarea owns selection and editing.
const token = /(?<comment>\/\/[^\n]*|--[^\n]*|#[ \t][^\n]*)|(?<str>'(?:''|[^'\n])*'|"[^"\n]*"|`[^`\n]*`)|(?<kw>\b(?:TRACE|PARAMETER|IN|FILE|TO|FROM|CALLS|DEFINITIONS|LOCATE|LINE|COLUMN|SYMBOL|LIFECYCLE|OVERVIEW|SELECT|WHERE|JOIN|AS|RULE|WHEN|BUILTIN|EMIT|AND|import|from|export|function|const|let|var|def|return|class|public|private|static|void|package|namespace|internal|fn|func|end|if|else)\b)|(?<fn>[\w$]+(?=\())|(?<num>\b\d+\b)/gi;
function paint(input) {
  const [numbers, layer] = input.parentElement.children;
  const value = input.value;
  const lines = value.split('\n').length;
  numbers.textContent = Array.from({length: lines}, (_, i) => i + 1).join('\n');
  layer.replaceChildren();
  let start = 0;
  if (value.length < 50000) {
    for (const match of value.matchAll(token)) {
      layer.append(value.slice(start, match.index));
      append(layer, 'span', match[0], Object.keys(match.groups).find(k => match.groups[k]));
      start = match.index + match[0].length;
    }
  }
  layer.append(value.slice(start) + '\n');
  input.onscroll = () => {
    layer.scrollTop = numbers.scrollTop = input.scrollTop;
    layer.scrollLeft = input.scrollLeft;
  };
  input.onscroll();
}
function position() {
  const prefix = source.value.slice(0, source.selectionStart);
  byId('position').textContent = 'Ln ' + prefix.split('\n').length + ', Col ' +
    (prefix.length - prefix.lastIndexOf('\n'));
}
source.onkeyup = source.onclick = source.onselect = position;
function showFile(path, line) {
  filename = path;
  source.value = draft.files[path];
  source.setSelectionRange(0, 0);
  source.setAttribute('aria-label', 'Edit ' + path);
  byId('file-path').textContent = path;
  for (const button of tabs.children) {
    const active = button.title === path;
    button.setAttribute('aria-pressed', active);
    if (active) tabs.scrollLeft = button.offsetLeft - tabs.firstChild.offsetLeft;
  }
  paint(source);
  if (line) {
    const rows = source.value.split('\n');
    const start = rows.slice(0, line - 1).join('\n').length + (line > 1 ? 1 : 0);
    source.focus();
    source.setSelectionRange(start, start + (rows[line - 1] || '').length);
    source.scrollTop = (line - 3) * parseFloat(getComputedStyle(source).lineHeight);
  }
  position();
}
function edited() {
  version++;
  timing.textContent = 'Edited · run again';
  timing.className = 'warn';
}
source.oninput = () => {
  draft.files[filename] = source.value;
  tabs.querySelector('[aria-pressed=true]').dataset.edited = source.value !== sample.files[filename];
  paint(source);
  position();
  edited();
};
query.oninput = () => {
  draft.query = query.value;
  paint(query);
  edited();
};
function choose(text) {
  query.value = draft.query = text;
  paint(query);
  execute();
}
function loadProject() {
  version++;
  sample = data.projects[project.selectedIndex];
  if (!drafts.has(sample)) drafts.set(sample, {files: {...sample.files}, query: sample.queries[0]});
  draft = drafts.get(sample);
  byId('project-name').textContent = label(sample);
  byId('hint').textContent = sample.hint;
  tabs.replaceChildren();
  for (const path of Object.keys(draft.files)) {
    const button = append(tabs, 'button', '');
    button.title = path;
    button.dataset.edited = draft.files[path] !== sample.files[path];
    const ext = path.split('.').pop();
    append(button, 'span', ext, 'ext ' + ext).setAttribute('aria-hidden', 'true');
    button.append(path.split('/').pop());
    button.onclick = () => showFile(path);
  }
  showFile(Object.keys(draft.files)[0]);
  preset.replaceChildren();
  byId('guide-examples').replaceChildren();
  sample.queries.forEach(text => {
    preset.add(new Option(text.replace(/\s+/g,' '), text));
    append(byId('guide-examples'), 'button', text).onclick = () => {
      dialog.close();
      choose(text);
    };
  });
  // The surrounding label supplies the prompt. Leave every preset selectable.
  preset.selectedIndex = -1;
  choose(draft.query);
}
project.onchange = loadProject;
preset.onchange = () => {
  if (preset.value) choose(preset.value);
  preset.selectedIndex = -1;
};
byId('reset').onclick = () => {
  if ((draft.query !== sample.queries[0] || Object.keys(draft.files).some(
    path => draft.files[path] !== sample.files[path])) && !confirm('Reset the query and files in this example?')) return;
  drafts.delete(sample);
  loadProject();
};

function display(result) {
  output.replaceChildren();
  timing.className = result.code || result.diagnostic ? 'warn' : '';
  timing.textContent = result.code ? 'Query error' :
    (result.diagnostic ? 'Warning' : 'Done') + ' · ' + Math.round(result.ms) + ' ms';
  if (result.diagnostic) append(output, 'span', result.diagnostic + '\n', 'error');
  const text = result.output;
  let offset = 0;
  // Match only the known example paths. SQL values and source text stay inert.
  if (text.length < 64000) {
    for (const match of text.matchAll(/([\w./-]+):(\d+)(?::\d+)?|\[(?:terminal|resolved)\]|[└├│─]+/g)) {
      output.append(text.slice(offset, match.index));
      if (match[1] && Object.hasOwn(draft.files, match[1])) {
        const file = append(output, 'button', match[0], 'location');
        file.onclick = () => showFile(match[1], Number(match[2]));
      } else if (match[1]) output.append(match[0]);
      else append(output, 'span', match[0], match[0][0] === '[' ? 'ok' : 'branch');
      offset = match.index + match[0].length;
    }
  }
  output.append(text.slice(offset));
  output.scrollTop = output.scrollLeft = 0;
  copy.disabled = !output.textContent;
}
function stop() {
  clearTimeout(timeout);
  worker?.terminate();
  worker = null;
}
function failure(message) {
  stop();
  run.disabled = false;
  display({code: 1, diagnostic: message, output: ''});
}
function execute() {
  if (!workerURL) return;
  if (run.disabled && worker) stop();
  if (!query.value.trim()) return failure('Enter a query or choose one from Try a query.');
  if (!worker) {
    worker = new Worker(workerURL);
    worker.onerror = () => failure('The browser engine stopped. Run the query again to restart it.');
  }
  const started = version;
  timing.className = '';
  timing.textContent = 'Running…';
  run.disabled = copy.disabled = true;
  output.textContent = '';
  worker.onmessage = ({data: result}) => {
    clearTimeout(timeout);
    run.disabled = false;
    if (result.fatal) return failure(result.fatal);
    display(result);
    if (started !== version) edited();
  };
  timeout = setTimeout(() => failure('The query took over 15 seconds. Try a narrower query.'), 15000);
  worker.postMessage({query: query.value, files: draft.files});
}
run.onclick = execute;
document.addEventListener('keydown', event => {
  if (event.key === 'Enter' && (event.ctrlKey || event.metaKey) && !dialog.open) {
    event.preventDefault();
    if (!run.disabled) execute();
  }
});
copy.onclick = async () => {
  try {
    await navigator.clipboard.writeText(output.textContent);
    timing.textContent = 'Copied';
  } catch {
    const range = document.createRange();
    range.selectNodeContents(output);
    getSelection().removeAllRanges();
    getSelection().addRange(range);
    timing.textContent = 'Selected · copy manually';
  }
};
function openDialog(licenses) {
  byId('dialog-title').textContent = licenses ? 'Open-source licenses' : 'Query guide';
  byId('help').hidden = licenses;
  byId('notices').hidden = !licenses;
  byId('notices').textContent = licenses ? data.notices : '';
  dialog.showModal();
  dialog.scrollTop = 0;
}
byId('guide').onclick = () => openDialog(false);
byId('licenses').onclick = () => openDialog(true);

async function boot() {
  if (host) {
    workerURL = new URL('worker.js', document.currentScript.src);
    execute();
    return;
  }
  const encoded = byId('bundle').textContent;
  const bytes = Uint8Array.from(atob(encoded), c => c.charCodeAt(0));
  const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip'));
  const code = await new Response(stream).arrayBuffer();
  workerURL = URL.createObjectURL(new Blob([code], {type:'text/javascript'}));
  execute();
}
loadProject();
boot().catch(() => {
  failure('Could not start WebAssembly. Open this page in a current browser and reload.');
  run.disabled = true;
});
