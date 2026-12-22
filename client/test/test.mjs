// node test.mjs <YurbaBrowser.exe>
import { launch } from '../yurba.mjs';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const exe = process.argv[2];
if (!exe) {
  console.log('usage: node test.mjs <YurbaBrowser.exe>');
  process.exit(2);
}

const pageUrl = pathToFileURL(join(dirname(fileURLToPath(import.meta.url)), 'page.html')).href;
const profile = mkdtempSync(join(tmpdir(), 'yurba-automation-'));

let passed = 0;
let total = 0;

function check(name, ok, detail) {
  total++;
  if (ok) passed++;
  console.log((ok ? 'PASS ' : 'FAIL ') + name + (detail !== undefined ? ' (' + JSON.stringify(detail) + ')' : ''));
}

let browser;
try {
  browser = await launch({ executablePath: exe, args: [pageUrl], env: { YURBA_BROWSER_PROFILE: profile } });

  const version = await browser.version();
  check('version', /^YurbaBrowser\//.test(version.Browser), version.Browser);

  const page = await browser.page();
  const consoleLines = [];

  await page.onConsole(m => consoleLines.push(m.text));
  await page.waitForLoad();

  check('title', (await page.title()) === 'Automation test', await page.title());
  check('evaluate with arguments', (await page.evaluate((a, b) => a * b, 6, 7)) === 42);
  check('evaluate a promise', (await page.evaluate(() => new Promise(r => setTimeout(() => r('later'), 50)))) === 'later');

  let error = '';
  try {
    await page.evaluate(() => { throw new Error('boom'); });
  } catch (e) {
    error = e.message;
  }

  check('evaluate throws', /boom/.test(error), error);

  await page.fill('#name', 'Мир');
  check('fill', (await page.inputValue('#name')) === 'Мир', await page.inputValue('#name'));

  await page.fill('#name', 'World');
  check('fill replaces', (await page.inputValue('#name')) === 'World', await page.inputValue('#name'));

  await page.click('#go');
  check('click', (await page.textContent('#out')) === 'Hello, World', await page.textContent('#out'));

  await page.type('#name', '!');
  check('type', (await page.inputValue('#name')) === 'World!', await page.inputValue('#name'));

  await page.hover('#hover-me');
  const hovered = await page.evaluate(() => getComputedStyle(document.getElementById('hover-me')).backgroundColor);
  check('hover', hovered === 'rgb(0, 128, 0)', hovered);

  await page.dblclick('#double');
  check('dblclick', (await page.textContent('#double')) === 'double clicked', await page.textContent('#double'));

  // a click on an empty spot focuses the body
  await page.clickAt(400, 5);
  await page.press('x');
  await page.press('Control+b');
  check(
    'press',
    (await page.textContent('#keys')).includes('x;') && (await page.textContent('#keys')).includes('b+ctrl;'),
    await page.textContent('#keys'),
  );

  check('waitForSelector', (await page.waitForSelector('#late', { timeout: 5000 })) > 0);

  let hiddenError = '';
  try {
    await page.waitForSelector('#hidden', { timeout: 300 });
  } catch (e) {
    hiddenError = e.message;
  }

  check('waitForSelector skips hidden', /timeout/.test(hiddenError), hiddenError);

  check('querySelectorAll', (await page.$$('button')).length === 2);

  await page.click('#far');
  check('click below the fold', (await page.textContent('#far')) === 'clicked', await page.textContent('#far'));

  const png = await page.screenshot();
  check('screenshot', png.length > 1000 && png.slice(1, 4).toString() === 'PNG', png.length);

  check('console', consoleLines.includes('page ready'), consoleLines.slice(0, 3));

  const second = await browser.newPage(pageUrl);
  check('newPage', (await second.title()) === 'Automation test' && (await browser.pages()).length === 2);
  await second.close();

  await page.goto(pageUrl + '#again');
  check('goto', (await page.url()).endsWith('#again'), await page.url());
} catch (e) {
  check('no errors', false, String(e && e.stack || e));
} finally {
  if (browser) await browser.close();

  try {
    rmSync(profile, { recursive: true, force: true });
  } catch { }
}

console.log('passed ' + passed + ' of ' + total);
process.exit(passed === total ? 0 : 1);
