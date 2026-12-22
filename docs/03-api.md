# API

Namespace `devtools` (`yurba::html::devtools::remote` for the server). The backend, the host interface and sessions are in
`devtools.h`, the server in `remote.h`.

## Adding the tools to a program

1. **Implement [`yurba::html::devtools::host`](#host)** for the page you show. It lives on the page's thread and fills `page_info`
   with the document and the script engine.
2. **Show the tools page** in a second view or window: load `yurba::html::devtools::frontend_html()` with the base URL
   `about:devtools` (`?theme=light` or `?theme=dark`; `&lang=ru` or `&lang=uk`, English otherwise), so the page gets `window.DevToolsHost`. Only the page loaded
   from that address may send protocol messages; treat everything else from it as untrusted. Its `<style>` starts with
   a `{{fonts}}` placeholder, which the program replaces with its own `@font-face` rules or with nothing.
3. **Connect them with a [session](#session)**: fill `session::ends` with functions that post tasks to each thread,
   create the backend on the target side (`std::make_shared<yurba::html::devtools::backend>(host, session)`, then `start()`), and
   deliver messages to the tools page. Create the session and call `session::start()` before the tools page starts
   loading: it sends its first message from its loader thread.
4. **Feed the backend**: call `on_navigation_start`, `on_page_ready`, `on_dom_changed` and `console(...)` as the page
   changes, and attach the backend's `net()` monitor to the page's requests so the Network panel sees them.
5. **Draw the overlay**: when `backend::has_overlay()` is true, call `backend::draw_overlay(dc, scale, scroll_x,
   scroll_y)` with a Direct2D context over the page while composing a frame (scroll in device px). The backend asks for
   repaints of the old and new highlight areas through `host::redraw`.
6. Optionally start the [remote server](#the-remote-server) with a provider that lists your pages.

Closing either side should close the session (`session::close()`), which detaches the backend.

## `host`

What the backend needs from the program that shows the page. Its methods are called on the inspected page's thread.

| Member | What it does |
| --- | --- |
| `page(page_info&)` | Fills the document, the script engine, URL, title, base URL, HTML source and `location.href` where it differs |
| `console_history()` | Messages logged before the session started |
| `relayout()`, `redraw(rect)`, `redraw_box(box)` | Applies changes made from the tools; repaints the overlay (`rect` in device px, null for everything; `box` in document CSS px) |
| `viewport(view)`, `scroll_position()`, `scroll_to(x, y)` | Geometry for the overlay and scrolling into view |
| `reload()`, `navigate(url)` | Page commands |
| `history_go(delta)` | The program's own Back (`delta < 0`) and Forward, where it has them |
| `fetch(url, referer, body, mime, error)` | Loads a resource for the Sources panel |
| `timer(on)` | While on, the program calls `backend::on_timer()` about every 400 ms (live updates) |
| `rendering_tools(paint_flashing, layout_borders)`, `perf()` | The Performance panel; `perf` returns cumulative `metrics` |
| `overlay_font(size)`, `overlay_font_fallback(layout)` | The [DirectWrite](https://learn.microsoft.com/en-us/windows/win32/directwrite/direct-write-portal) font of the highlight labels |
| `input_mouse`, `input_key`, `input_text`, `cursor`, `capture`, `device_scale` | Automation (below); the defaults refuse |

Automation input is in CSS px of the viewport. `host::mouse_event` has `kind` (`move`, `press`, `release`, `wheel`),
`x`, `y`, `button` (0 left, 1 middle, 2 right), `clicks` (2 on the second press of a double click), `delta_x`,
`delta_y` (CSS px, positive scrolls down and right) and `modifiers` (1 Alt, 2 Ctrl, 4 Meta, 8 Shift).
`input_key(down, vk, key, modifiers)` takes a virtual-key code and the DOM `key`; `input_text(text, after_key)` types
text, and with `after_key` it is the text of the key just pressed, which `preventDefault` on its `keydown` cancels.
`cursor()` is the CSS cursor the view shows after the last mouse event. `capture(bgra, width, height)` gives the view
as premultiplied BGRA in device px.

## `session`

Connects one tools page (or one remote client) with one backend across threads. Held by `std::shared_ptr`; page
threads hold weak references.

| Member | What it does |
| --- | --- |
| `session(ends)` | Makes the session |
| `start()` | Connects both sides |
| `to_target(json)` | Posts a message to the target thread, where the backend handles it (any thread) |
| `to_frontend(json)` | Posts a message to the tools page (any thread) |
| `close()`, `closed()` | Disconnects both sides and detaches the backend |

`session::ends`:

| Field | What it does |
| --- | --- |
| `post_target(task)`, `post_frontend(task)` | Run a task on that side's thread |
| `attach(session)`, `detach(session*)`, `backend_of()` | Create, connect and remove the page's backend, on the target thread; `detach` removes it only if it belongs to this session |
| `set_frontend(weak session)`, `deliver(json)` | Connect the tools page and hand it a message, on its thread |
| `send_target(json)` | Optional, for a target in another process: `to_target` hands it the message on the calling thread instead of posting it to `backend_of()`. The other process runs its own session on the page, whose `deliver` sends the answers back to be passed to this session's `to_frontend` |
| `keep()`, `drop()` | Optional: keep both sides alive while the session exists |

A page has one backend at a time: a new session (another tools window or a remote client) takes it over, and the
previous one is closed.

## `backend`

Answers the protocol for one page. Owned by the host; called on the page thread except where noted.

| Member | What it does |
| --- | --- |
| `backend(host*, weak session)`, `start()` | Makes it; `start` once a `shared_ptr` owns it |
| `detach()`, `owned_by(session*)` | Leaves the session; whether it belongs to that session |
| `handle(message)` | Parses a protocol message and answers it |
| `emit(json)`, `event(method, params_json)` | Sends a message or an event to the other side (any thread) |
| `on_navigation_start(url)`, `on_page_ready()`, `on_dom_changed()` | What happens to the page |
| `on_timer()` | Live updates, while `host::timer` is on |
| `console(level, text, json)`, `agent_event(json)` | A console message and an event of the in-page agent (any thread) |
| `live_console()` | The page's console should hand its objects over: a tools window, or a client that sent `Runtime.enable` or `Console.enable` |
| `node_id(element)`, `node(id)` | Protocol node ids (any thread) |
| `inspecting()`, `inspect_hover(...)`, `inspect_pick(...)` | Inspect mode: the program passes mouse moves and the click |
| `has_overlay()`, `draw_overlay(dc, scale, scroll_x, scroll_y)` | The highlight, drawn on an [`ID2D1DeviceContext5`](https://learn.microsoft.com/en-us/windows/win32/api/d2d1_3/nn-d2d1_3-id2d1devicecontext5) |
| `net()` | The `net_log`: a `yurba::html::net::monitor` that records requests, WebSocket frames and response bodies for the Network panel |

Other functions: `frontend_html()` (the tools page), `now_ms()` (ms since 1970), `next_console_seq()`, and in
`remote.h` `base64(data, size)` and `encode_png(bgra, width, height, stride, png)` (premultiplied BGRA in).

## The remote server

```cpp
#include <remote.h>

class my_provider : public yurba::html::devtools::remote::provider
{
public:
    std::vector<yurba::html::devtools::remote::target> targets() override;          // id, type, title, url of each page
    bool target_ends(const std::string& id, yurba::html::devtools::session::ends& e) override;   // the page's half of a session
    std::string open(const std::string& url) override;                  // optional: new page, returns its id
    bool close(const std::string& id) override;                         // optional
    bool activate(const std::string& id) override;                      // optional: show the page's tab
    void quit() override;                                               // optional: Browser.close
    std::string product() override { return "MyApp/1.0"; }
};

int port = yurba::html::devtools::remote::start(9222, std::make_shared<my_provider>());   // 0: any free port; returns 0 on failure
// ...
yurba::html::devtools::remote::stop();
```

`start` prints `DevTools listening on ws://127.0.0.1:<port>/devtools/browser` to stderr, as Chrome does; clients that
passed port 0 read the port from this line. Its optional third argument receives the reason of a failure, a second
`start` returns the port already in use, and `remote::port()` returns it later.
`port_from_command_line(GetCommandLineW())` reads `--remote-debugging-port=N` (or `--remote-debugging-port N`) and
returns -1 without it.

The provider is called on the server's threads. `target_ends` connects the session to the page's thread exactly like a
tools window does, so a remote session takes over the page's backend and an open tools window disconnects.

| Address | What |
| --- | --- |
| `GET /json/version` | Product and the browser WebSocket |
| `GET /json/list` (or `/json`) | Pages: `id`, `title`, `url`, `webSocketDebuggerUrl` |
| `PUT /json/new?<url>`, `PUT /json/close/<id>` | Opens or closes a page |
| `/json/activate/<id>` | Answered and does nothing; use `Target.activateTarget` |
| `ws://127.0.0.1:<port>/devtools/page/<id>` | A session with one page: every backend method |
| `ws://127.0.0.1:<port>/devtools/browser` | `Target.getTargets`, `Target.createTarget`, `Target.activateTarget`, `Target.closeTarget`, `Browser.getVersion`, `Browser.close` |

## Protocol methods

Messages are JSON in the shape of the [Chrome DevTools Protocol](https://chromedevtools.github.io/devtools-protocol/):
`{"id", "method", "params"}` and events `{"method", "params"}`. Methods Chrome has keep Chrome's names and parameters:

| Domain | Methods |
| --- | --- |
| `DOM` | `getDocument`, `getChildren`, `getOuterHTML`, `setOuterHTML`, `setAttribute`, `removeAttribute`, `setText`, `remove`, `querySelector`, `querySelectorAll`, `getBoxModel`, `scrollIntoView`; own: `getChildrenMany`, `getPath`, `nodePaths`, `select`, `duplicate`, `toggleHidden`, `setAttributesText`, `highlight`, `hideHighlight`, `setInspectMode` |
| `CSS` | `getStyles`, `setRuleText`, `setRuleSelector`, `addRule`, `setInlineStyle` |
| `Runtime` | `enable`, `evaluate` (promise results arrive as `Runtime.asyncResult`), `getProperties`, `getProperty`, `release`, `completions`, `copyValue`, `storeGlobal` |
| `Console` | `enable` |
| `Network` | `getResponseBody`, `clear` |
| `Page` | `navigate`, `reload`, `goBack`, `goForward` (the program's own Back and Forward), `getResources`, `getResourceContent`, `captureScreenshot` (PNG, base64), `getLayoutMetrics` |
| `Input` | `dispatchMouseEvent` (its result has `cursor`, the CSS cursor afterwards, where the program reports it), `dispatchKeyEvent`, `insertText` |
| `Storage` | `get`, `setItem`, `removeItem`, `deleteCookie`, `clear` |
| `Overlay`, `Performance` | `setRenderingTools`; `getMetrics` |
| `DevTools` | `attach`: the other side is ready for events |

The backend holds its events until the other side sends `DevTools.attach`. A tools window then gets the page's console
with its objects; a remote session gets the console's text only, until it sends `Runtime.enable` or `Console.enable`.

## The Node client

`client/yurba.mjs` uses Node's built-in WebSocket (Node 22+) and no packages.

- `launch({executablePath, args, env, timeout, port})` starts the program with `--remote-debugging-port=<port>`
  (0 by default) and waits for the `DevTools listening` line (`timeout`: 15 s by default).
- `connect('http://127.0.0.1:9222')` attaches to a running program.
- `Browser`: `page()`, `pages()`, `newPage(url)`, `activate(page)` (shows its tab), `version()`, `close()`.
- `Page`: `goto`, `goBack`, `goForward`, `reload`, `click`, `dblclick`, `clickAt`, `hover`, `mouse`, `wheel`, `fill`,
  `type`, `press`, `evaluate`, `waitForSelector`, `waitForFunction`, `waitForLoad`, `waitForTimeout`, `$`, `$$`,
  `textContent`, `inputValue`, `title`, `url`, `content`, `screenshot`, `onConsole`, `send` (any raw method), `close`.
  `click` waits for the element, scrolls to it and clicks its centre; `press` takes chords such as `Control+b`;
  `waitForSelector` waits for a visible element; `screenshot` takes an optional `clip` in page CSS px. Waits time out
  after `page.timeout`, 30 s by default.

Next: [Architecture](04-architecture.md).
