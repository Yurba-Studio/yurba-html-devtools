# Testing

The library is tested through a program that runs the remote server. The client's test is written for YurbaBrowser:
it starts it with a temporary profile (`YURBA_BROWSER_PROFILE`) and checks that the product name starts with
`YurbaBrowser/`. Build YurbaBrowser's `x64-release` preset, then run:

```
node client/test/test.mjs <path to YurbaBrowser.exe>
```

YurbaBrowser's workspace check (`bash ../YurbaBrowser/tools/scripts/check.sh` from Git Bash) runs it as `automation`.

`node client/test/strings.mjs` needs no build: it checks that every text of the tools page and every error of the
backend has a Russian and a Ukrainian translation with the same arguments, and that none is unused. The workspace check
runs it as `devtools strings`.

`test.mjs` checks, against `client/test/page.html`:

- `version` and the product name;
- `title`, `evaluate` with arguments, with a promise, and a thrown error;
- `fill` with non-ASCII text and again replacing it, `click`, `type`;
- `hover` (the `:hover` style applied), `dblclick`, `clickAt` on an empty spot, `press` with a key and with
  `Control+b`;
- `waitForSelector` for an element added later, and timing out on a hidden one; `$$`;
- `click` on an element below the fold;
- `screenshot` (a PNG); `onConsole` receiving the page's message;
- `newPage`, `pages`, closing a page, `goto` to a new URL.

It prints `PASS` or `FAIL` for each check and `passed N of M`, and exits with 0 when all passed.
