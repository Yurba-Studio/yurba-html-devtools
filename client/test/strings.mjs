// node strings.mjs: every text of the tools page is in frontend/strings.js, in every language, and nothing else is.
import { readFileSync, readdirSync } from 'node:fs';

const read = name => readFileSync(new URL('../../' + name, import.meta.url), 'utf8');
const strings = new Function(read('frontend/strings.js') + '; return STRINGS;')();
const page = read('frontend/devtools.html');

// these answer automation clients, not the tools page
const sources = readdirSync(new URL('../../src/', import.meta.url))
  .filter(name => name.endsWith('.cpp') && !['automation.cpp', 'remote.cpp'].includes(name));

const backend = sources.map(name => read('src/' + name)).join('\n');

let passed = 0;
let total = 0;

function check(name, problems) {
  total++;
  if (!problems.length) passed++;
  console.log((problems.length ? 'FAIL ' : 'PASS ') + name + (problems.length ? ': ' + problems.join(' | ') : ''));
}

const start = page.indexOf('<script');
const markup = page.slice(page.indexOf('<body'), start);
const script = page.slice(start);
const used = new Set();

for (const m of script.matchAll(/\btr\('((?:[^'\\]|\\.)*)'/g))
  used.add(m[1].replace(/\\(.)/g, '$1'));

for (const m of backend.matchAll(/\berror = "((?:[^"\\]|\\.)*)";/g))
  used.add(m[1]);

// names that are the same in every language
const same = new Set(['Fetch/XHR', 'Doc', 'CSS', 'JS', 'WS', 'Local storage', 'Session storage', 'Cookies', '›']);
for (const m of markup.matchAll(/>([^<>]+)<|(?:title|placeholder)="([^"]+)"/g)) {
  const text = (m[1] || m[2]).trim();

  if (text && !same.has(text)) used.add(text);
}

const marks = text => (text.match(/\{\d\}/g) || []).sort().join();

check('every text is translated', [...used].filter(t => !Object.hasOwn(strings, t)));
check('no unused translations', Object.keys(strings).filter(t => !used.has(t)));
check('each text has Russian and Ukrainian', Object.keys(strings).filter(t => strings[t].length !== 2 || strings[t].some(s => !s)));
check('the same arguments', Object.keys(strings).filter(t => strings[t].some(s => marks(s) !== marks(t))));
check('safe in markup', Object.entries(strings).flat(2).filter(s => /[<>&"]/.test(s)));
check('the page and the backend are in English', [...(page + backend).matchAll(/.*[\u0400-\u04ff].*/g)].map(m => m[0].trim().slice(0, 80)));

console.log(`passed ${passed} of ${total}`);
process.exit(passed === total ? 0 : 1);
