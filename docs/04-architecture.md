# Architecture

## The pieces

```mermaid
flowchart LR
    subgraph tools["tools page (frontend/devtools.html)"]
        S["DevToolsHost.send(json)"]
        R["DevToolsHost.onmessage"]
    end
    subgraph page["inspected page"]
        H["backend::handle"]
        E["backend::emit / event"]
    end
    S --> T["session::to_target"] -->|"target thread"| H
    E -->|"tools thread"| F["session::to_frontend"] --> R
    RC["remote client"] -->|"WebSocket"| SV["server (remote.cpp)"] --> SE["session"] -->|"same path as the tools page"| H
```

- **The tools page** is an ordinary page shown in its own view or window. It gets `window.DevToolsHost` only when it
  is loaded with the base URL `about:devtools`.
- **`backend`** reads the YurbaHTML document directly (tree, matched rules, computed style, box model, highlight
  overlay) and reaches the page's scripts through YurbaHTML-JS (`engine::devtools_call` and `devtools_message`). The
  in-page agent lives in YurbaHTML-JS's `src/dom/08-devtools.js`: console, evaluation, object properties,
  completions.
- **`net_log`** is a `yurba::html::net::monitor` on the network thread that records the page's requests, WebSocket frames and
  response bodies; a body stops being kept once it is too large, and its size is still counted.
- **`host`** is the program's side; **`session`** joins the two threads.
- **The server** accepts HTTP and WebSocket connections on `127.0.0.1` and makes one session per page connection.

## Source layout

```
include/yurba/html/devtools/  devtools.h (backend, host, session, net_log), remote.h (server, base64, encode_png)
src/devtools.cpp    the backend: sessions, backend::handle parses a message, backend::call picks the method
src/dom.cpp         node ids, the tree and the DOM.* methods
src/styles.cpp      matched rules, computed style, the box model and the CSS.* methods
src/resources.cpp   the page's resources and storage
src/overlay.cpp     the highlight and element picking
src/net_log.cpp     net_log: requests, WebSocket frames and response bodies
src/automation.cpp  the automation methods: input, screenshots, layout metrics, DOM queries (backend::automation)
src/remote.cpp      the server: HTTP and WebSocket, /json/* addresses, the browser endpoint (Target.*, Browser.*)
frontend/           devtools.html: the tools page (about 2800 lines of HTML, CSS and JavaScript), strings.js: its texts in
                    Russian and Ukrainian
cmake/              embed_file.cmake: turns the tools page into devtools_frontend.cpp
client/             yurba.mjs (the Node client), test/test.mjs and test/page.html (its test), test/strings.mjs (the translations)
```

## The embedded page

`cmake/embed_file.cmake` turns `frontend/devtools.html` into `devtools_frontend.cpp` at build time, so editing the page
rebuilds the library. The page becomes a byte array, not a string literal, because MSVC limits one string literal to
64 KB. The theme comes from the URL (`about:devtools?theme=dark`), and the `DevTools.theme` event changes it later.

The page's texts are English in the code: `tr('Copy URL')` in the script, plain text in the markup. `frontend/strings.js`
maps each to Russian and Ukrainian, and `embed_file.cmake` puts it into the page. The language comes from the URL
(`&lang=uk`) when the tools open. The backend's errors are English in the protocol and translated by the page. A new
language is one more column in `strings.js` and its code in `languages`.

## Threads

The tools page and the inspected page may run on different threads, and a remote client on the server's threads.
Every message crosses through the session: `to_target` posts it to the page's thread with `post_target`, the backend
answers there, and `to_frontend` posts the answer with `post_frontend`. Node ids and pending events have locks, because `emit`, `console` and `node_id` may be called from any thread. A target in
another process gets the message as is through `send_target`, and a session in that process runs the backend.

## The protocol

The backend implements the set of methods the tools page and the automation client need, not all of CDP. A new method
goes into `backend::call` (`src/devtools.cpp`), its `DOM.*` and `CSS.*` parts (`src/dom.cpp`, `src/styles.cpp`) or
`backend::automation` (`src/automation.cpp`), with Chrome's name and
parameter shape when Chrome has the method; work that needs the page's scripts goes into the in-page agent and is
called through `engine::devtools_call`; work that needs the program becomes a virtual of `host` whose default refuses.
Methods of the browser endpoint go into `src/remote.cpp`, with a `provider` method if they need the program.

## Input and screenshots

Automation input goes straight into the engine through `host::input_mouse`, `input_key` and `input_text`, not through
Windows: the window may be covered, the keyboard layout does not matter, and nothing reaches other programs. A
screenshot is `host::capture`, premultiplied BGRA encoded with `encode_png`: exactly what the engine drew.

## Security

- The server listens on `127.0.0.1` only.
- A WebSocket handshake with an `Origin` header, which a web page always sends, is rejected.
- A `Host` header other than `127.0.0.1`, `localhost` or `[::1]` is rejected (DNS rebinding).
- Opening and closing pages over HTTP takes `PUT`: any page can send a `GET` to the server, but a cross-site `PUT`
  needs a preflight.

Any program on the computer can still drive the pages: start the server only in development and test builds, or
behind an explicit flag such as `--remote-debugging-port`.

Next: [Testing](05-testing.md).
