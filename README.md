# YurbaHTML-DevTools

Developer tools and a Chrome DevTools Protocol server for YurbaHTML pages, with a Playwright-like Node client

[Documentation](docs/index.md) ⋅ [Getting started](docs/01-start.md) ⋅ [Building](docs/02-building.md) ⋅ [API](docs/03-api.md)

```js
import { launch } from './client/yurba.mjs';

const browser = await launch({ executablePath: 'path/to/program.exe' });
const page = await browser.page();
await page.goto('https://example.com');
await page.click('a');
console.log(await page.evaluate(() => document.title));
await page.screenshot({ path: 'shot.png' });
await browser.close();
```

## What it has

- **The tools page**: one HTML page compiled into the library, shown by the program in a view or window of its own.
- **Elements**: the DOM tree with live updates, editing of attributes, text and outer HTML, matched CSS rules with
  editing, computed values, the box model, highlight and inspect mode, `:hov` states.
- **Console**: messages with object previews (also the ones logged before the tools opened, when the program keeps
  them), evaluation with completions, copy and store as global.
- **Sources, Network, Application, Performance**: the page's HTML and scripts; every request with headers, timing,
  response bodies and WebSocket frames; cookies, `localStorage` and `sessionStorage`; frame, layout, paint and script
  counters, paint flashing and layout borders.
- **The backend**: about 55 methods in the shape of the Chrome DevTools Protocol, with Chrome's names where Chrome has
  the method, answered from the YurbaHTML document and the page's in-page script agent.
- **The remote server**: the same protocol over WebSocket on `127.0.0.1`, like Chrome's `--remote-debugging-port`,
  with `/json/*` addresses and a browser endpoint (`Target.*`, `Browser.*`); input goes straight into the engine and
  screenshots are exactly what the engine drew.
- **The Node client** (`client/yurba.mjs`, Node 22+, no packages): `launch` and `connect`, pages with `goto`, `click`,
  `fill`, `press`, `evaluate`, `waitForSelector`, `screenshot` and the rest.

A program links the static library `yurba-html-devtools` and implements `yurba::html::devtools::host` for the page it shows.

## Build and test

```
cmake --preset x64-release
cmake --build --preset x64-release
node client/test/test.mjs <path to YurbaBrowser.exe>
```
