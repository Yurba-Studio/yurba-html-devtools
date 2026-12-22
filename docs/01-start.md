# Getting started

## Driving a page

A Node script that starts a program running the remote server, fills a form on a page, and saves a screenshot:

```js
import { launch } from './client/yurba.mjs';

const browser = await launch({ executablePath: 'path/to/program.exe',
                               env: { /* extra environment, e.g. a temporary profile folder */ } });
const page = await browser.page();            // the first page
await page.goto('https://example.com');
await page.fill('input[name=q]', 'text');
await page.press('Enter');
await page.waitForLoad();
console.log(await page.title());
await page.screenshot({ path: 'shot.png' });  // PNG of exactly what the engine drew
await browser.close();
```

- `launch` starts the program with `--remote-debugging-port=0` and reads the port from the `DevTools listening on`
  line the server prints to stderr.
- `fill` and `press` send input into the engine, not through Windows: the window may be covered and the keyboard
  layout does not matter.
- The program must start the server (`yurba::html::devtools::remote::start`) when it gets the flag.

## The main pieces

| Class or call | What it is |
| --- | --- |
| `yurba::html::devtools::host` | What the program showing the page implements |
| `yurba::html::devtools::backend` | Answers the protocol for one page |
| `yurba::html::devtools::session` | Connects a tools page or a remote client with a backend across threads |
| `yurba::html::devtools::frontend_html()` | The tools page, loaded with the base URL `about:devtools` |
| `yurba::html::devtools::remote::start`, `stop`, `provider` | The remote-debugging server on `127.0.0.1` |
| `launch`, `connect` in `client/yurba.mjs` | The Node client |

Next: [Building](02-building.md), then the [API](03-api.md).
