# PUDN developer tools

The developer tools are a browser extension that shows whether a page uses PUDN, and what the page holds: its objects, the sources it takes them from, the blocks it has checked, and the time each step took. They are meant for people who build with PUDN, and for people who want to see how a page reads through PUDN.

## Installation

The extension runs in a Chromium-based browser, version 111 or later. Open the extensions page of the browser, turn on developer mode, and load the folder `packages/devtools/extension` as an unpacked extension. Pages that were open before the extension was loaded must be loaded again, because the extension has to be in place before a page's programs start.

When a page uses PUDN, the toolbar icon takes its coloured form, and its popup says why the page was recognised. The panel is in the developer tools of the browser, under the tab named PUDN. The object list shows every object the page has. The views are Overview, which summarises the selected object; Peers, which lists the sources with their states and the requests each has open; Blocks, which shows the blocks held, checked and still missing; Files, which lists the files of the object with their progress; Speed, which shows the rate over time; and Profiler. The profiler draws one lane for each source, with every request as a bar, and it marks the moments when a reader waited for a block. The wheel zooms in, dragging moves the picture, Pause stops it, Clear starts from the current moment, and Show all fits the whole time into the picture.

The panel can save a recording with Save and load one with Open a recording. A recording is a JSON file that holds links and source addresses, so it should be shared with the same care as the links themselves.

## What is recognised

The extension recognises two kinds of page. A page that uses the JavaScript package reports its downloads, shares and session objects. A site that publishes its pages as objects, and keeps their blocks in a service worker, is read through the blocks it has kept. The extension looks at the names of the caches and at the links of the page, and it reads nothing else of a page that uses no PUDN.

## Privacy

The extension needs access to pages on http and https addresses, because it must be ready before a page's programs start. It asks for no other permission, and it sends nothing outside the browser. The page can see the inspector object that the extension places in it, so a page can detect that the extension is installed.

## Limits

Only the top page is read, not its frames or workers. A session reports totals and not single peers or blocks. The inspector keeps the last 20,000 traffic reports and folds older ones into totals. The extension is not published in any store.

## Building and testing

`bash packages/devtools/build.sh` makes `dist/pudn-devtools.zip`. With `ICONS=1` the icons are drawn again from the brand mark, which needs rsvg-convert and magick.

Tests run with `cd packages/devtools && npm test`. They need Node 22, the built `pudn` command, and a browser for the browser part. The environment variable `PUDN_BROWSER` names another browser to use.
