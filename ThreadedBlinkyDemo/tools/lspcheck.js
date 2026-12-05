// lspcheck.js: check a folder of SysML v2 files with the language server that
// ships in the "SysML v2.0 Language Support" VS Code extension (jamied.sysml-v2-support).
//
// Usage:
//   node tools/lspcheck.js [serverPath] <modelDir> [options]
//
//   serverPath   path to the extension's server.js. Optional: if omitted, the newest
//                installed jamied.sysml-v2-support extension under ~/.vscode/extensions is used.
//   modelDir     folder to check; every .sysml file under it is opened.
//
// Options:
//   --all          also print info/hint diagnostics (default: errors and warnings only)
//   --model        per-file summary of element kinds from the server's sysml/model request
//   --dump=<file>  with --model: for files ending in <file>, print views, relationships,
//                  sequence and activity data (what the diagrams are drawn from)
//   --defs         ask for the definition of every name used and list those that do not
//                  resolve. This catches broken feature chains, satisfy/allocate targets
//                  and similar, which the extension's own validation does not report.
//                  Skipped, because the server cannot resolve them even when they are
//                  correct: names declared as `event occurrence` in the same file (message
//                  endpoints) and interface end names written as `connect end ::> x to ...`.
//
// Exit code: 0 = no errors, 1 = errors (or, with --defs, unresolved names), 2 = tool failure.
//
// Example (from ThreadedBlinkyDemo):
//   node tools/lspcheck.js model --defs
'use strict';
const { spawn } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');

const args = process.argv.slice(2);
const flags = args.filter(a => a.startsWith('--'));
const positional = args.filter(a => !a.startsWith('--'));
const wantModel = flags.includes('--model');
const dump = flags.find(f => f.startsWith('--dump='));

function findServer() {
  const extDir = path.join(os.homedir(), '.vscode', 'extensions');
  const candidates = fs.existsSync(extDir)
    ? fs.readdirSync(extDir).filter(n => n.toLowerCase().startsWith('jamied.sysml-v2-support-'))
    : [];
  const version = n => n.split('-').pop().split('.').map(Number);
  candidates.sort((a, b) => {
    const va = version(a), vb = version(b);
    for (let i = 0; i < 3; i++) if ((va[i] || 0) !== (vb[i] || 0)) return (vb[i] || 0) - (va[i] || 0);
    return 0;
  });
  for (const c of candidates) {
    const p = path.join(extDir, c, 'node_modules', 'sysml-v2-lsp', 'dist', 'server', 'server.js');
    if (fs.existsSync(p)) return p;
  }
  return null;
}

const serverPath = positional.length >= 2 ? positional[0] : findServer();
const modelDir = positional.length >= 2 ? positional[1] : positional[0];
if (!modelDir || !serverPath) {
  console.error(!modelDir ? 'usage: node lspcheck.js [serverPath] <modelDir> [--all] [--model] [--dump=<file>] [--defs]'
    : 'SysML language server not found; install the jamied.sysml-v2-support extension or pass serverPath.');
  process.exit(2);
}

function walk(d) {
  return fs.readdirSync(d, { withFileTypes: true }).flatMap(e =>
    e.isDirectory() ? walk(path.join(d, e.name)) : e.name.endsWith('.sysml') ? [path.join(d, e.name)] : []);
}
const files = walk(modelDir).sort();
const uriOf = f => pathToFileURL(f).href;

const child = spawn(process.execPath, [serverPath, '--stdio'], { stdio: ['pipe', 'pipe', 'pipe'] });
child.stderr.on('data', () => {});
let buf = Buffer.alloc(0), nextId = 1;
const pending = new Map(), diags = new Map();
child.stdout.on('data', chunk => {
  buf = Buffer.concat([buf, chunk]);
  for (;;) {
    const sep = buf.indexOf('\r\n\r\n');
    if (sep < 0) return;
    const len = +/Content-Length: (\d+)/i.exec(buf.slice(0, sep).toString())[1];
    if (buf.length < sep + 4 + len) return;
    const msg = JSON.parse(buf.slice(sep + 4, sep + 4 + len).toString());
    buf = buf.slice(sep + 4 + len);
    if (msg.id !== undefined && pending.has(msg.id) && (msg.result !== undefined || msg.error)) {
      pending.get(msg.id)(msg); pending.delete(msg.id);
    } else if (msg.method === 'textDocument/publishDiagnostics') {
      diags.set(msg.params.uri, msg.params.diagnostics);
    } else if (msg.id !== undefined && msg.method) {
      // answer server-to-client requests so the server does not stall
      send({ jsonrpc: '2.0', id: msg.id, result: msg.method === 'workspace/configuration' ? msg.params.items.map(() => null) : null });
    }
  }
});
function send(o) { const s = JSON.stringify(o); child.stdin.write(`Content-Length: ${Buffer.byteLength(s)}\r\n\r\n${s}`); }
function request(method, params) { const id = nextId++; send({ jsonrpc: '2.0', id, method, params }); return new Promise(r => pending.set(id, r)); }
function notify(method, params) { send({ jsonrpc: '2.0', method, params }); }
const sleep = ms => new Promise(r => setTimeout(r, ms));

(async () => {
  const root = uriOf(path.resolve(modelDir));
  await request('initialize', { processId: process.pid, rootUri: root, workspaceFolders: [{ uri: root, name: 'model' }],
    capabilities: { textDocument: { publishDiagnostics: {} }, workspace: { configuration: true, workspaceFolders: true } } });
  notify('initialized', {});
  for (const f of files) notify('textDocument/didOpen', { textDocument: { uri: uriOf(f), languageId: 'sysml', version: 1, text: fs.readFileSync(f, 'utf8') } });

  // wait until every file has diagnostics and they have been stable for a while
  let stable = 0, last = '';
  for (let t = 0; t < 120 && stable < 6; t++) {
    await sleep(500);
    const snap = JSON.stringify([...diags.entries()]);
    stable = (files.every(f => diags.has(uriOf(f))) && snap === last) ? stable + 1 : 0;
    last = snap;
  }

  let total = 0;
  const sev = ['', 'ERROR', 'WARN', 'INFO', 'HINT'];
  for (const f of files) {
    const ds = diags.get(uriOf(f)) || [];
    const rel = path.relative(modelDir, f);
    const shown = ds.filter(d => d.severity <= 2);
    total += ds.filter(d => d.severity === 1).length;
    console.log(`== ${rel}: ${ds.filter(d => d.severity === 1).length} errors, ${ds.filter(d => d.severity === 2).length} warnings, ${ds.filter(d => d.severity > 2).length} info/hints${diags.has(uriOf(f)) ? '' : ' (NO DIAGNOSTICS RECEIVED)'}`);
    for (const d of (flags.includes('--all') ? ds : shown)) console.log(`   ${sev[d.severity]} ${d.range.start.line + 1}:${d.range.start.character + 1} ${d.message}`);
  }

  if (wantModel) {
    for (const f of files) {
      const r = await request('sysml/model', { textDocument: { uri: uriOf(f) } });
      const res = r.result || {};
      const counts = {};
      const visit = es => (es || []).forEach(e => { counts[e.type] = (counts[e.type] || 0) + 1; visit(e.children); });
      visit(res.elements);
      console.log(`-- model ${path.relative(modelDir, f)}: ${JSON.stringify(counts)} relationships=${(res.relationships || []).length}`);
      if (dump && f.endsWith(dump.slice(7))) {
        console.log('   result keys: ' + Object.keys(res).join(', '));
        const views = es => (es || []).forEach(e => { if (e.type === 'view') console.log(`   VIEW ${e.name}: ${JSON.stringify(e.attributes)}`); views(e.children); });
        views(res.elements);
        for (const rel of res.relationships || []) console.log(`   rel ${rel.type}: ${rel.source} -> ${rel.target}${rel.name ? ' [' + rel.name + ']' : ''}`);
        for (const k of ['sequenceDiagrams', 'stateMachines']) if (res[k]) console.log(`   ${k}: ` + JSON.stringify(res[k]).slice(0, 4000));
        for (const a of res.activityDiagrams || []) {
          console.log(`   activity ${a.name}: nodes=${(a.actions || []).map(x => x.name + ':' + x.type).join(', ')}`);
          for (const fl of a.flows || []) console.log(`     flow ${fl.from} -> ${fl.to}${fl.condition ? ' [' + fl.condition + ']' : ''}${fl.guard ? ' [' + fl.guard + ']' : ''}`);
          for (const d of a.decisions || []) console.log(`     decision ${d.name}: ${(d.branches || []).map(b => b.condition + '->' + b.target).join(' | ')}`);
        }
      }
    }
  }

  let unresolved = 0;
  if (flags.includes('--defs')) {
    const kw = new Set(('package part def port item attribute requirement subject doc private public import abstract variation variant ' +
      'connect to interface end use case actor objective include view expose satisfy by dependency from require constraint state entry then ' +
      'transition first accept after if and or not do action out in decide merge succession done start occurrence event message of ref ' +
      'exhibit perform allocate allocation metadata verification verify true false').split(' '));
    for (const f of files) {
      const text = fs.readFileSync(f, 'utf8');
      // blank out comments and strings, keeping offsets
      const clean = text.replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*|"[^"\n]*"|'[^'\n]*'/g, m => m.replace(/[^\n]/g, ' '));
      const lines = clean.split('\n');
      // event occurrences: the server does not resolve references to them
      const events = new Set([...clean.matchAll(/\bevent\s+occurrence\s+([A-Za-z_]\w*)/g)].map(x => x[1]));
      const misses = [];
      for (let ln = 0; ln < lines.length; ln++) {
        const re = /[A-Za-z_]\w*/g; let m;
        while ((m = re.exec(lines[ln]))) {
          if (kw.has(m[0]) || events.has(m[0])) continue;
          if (/^\s*::>/.test(lines[ln].slice(m.index + m[0].length))) continue; // interface end name
          // skip names being declared (preceded by a declaring keyword)
          const before = lines[ln].slice(0, m.index);
          if (/\b(def|part|port|item|attribute|requirement|state|action|transition|occurrence|event|message|view|actor|subject|package|dependency|allocation|interface|merge|decide|end|case|verification|in|out)\s+(<[^>]*>\s*)?$/.test(before)) continue;
          if (/\b(then|first)\s+(state|action)\s+$/.test(before)) continue;
          const r = await request('textDocument/definition', { textDocument: { uri: uriOf(f) }, position: { line: ln, character: m.index + 1 } });
          const res = r.result;
          if (!res || (Array.isArray(res) && res.length === 0)) misses.push(`${ln + 1}:${m.index + 1} Unresolved reference '${m[0]}'   | ${text.split('\n')[ln].trim()}`);
        }
      }
      unresolved += misses.length;
      console.log(`## defs ${path.relative(modelDir, f)}: ${misses.length} unresolved`);
      misses.forEach(x => console.log('   ' + x));
    }
    console.log(`TOTAL UNRESOLVED: ${unresolved}`);
  }

  console.log(`TOTAL ERRORS: ${total}`);
  child.kill();
  process.exit(total > 0 || unresolved > 0 ? 1 : 0);
})().catch(e => { console.error(e); child.kill(); process.exit(2); });
