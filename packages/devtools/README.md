# PUDN developer tools

The developer tools are a browser extension that shows whether a page uses PUDN, and what the page holds: its objects, the sources that supply them, the blocks it has checked, and the time each step took. They are meant for people who build with PUDN, and for people who want to see how a page reads through PUDN.

## Installation

The extension runs in a Chromium-based browser, version 111 or later. Open the extensions page of the browser, turn on developer mode, and load the folder `packages/devtools/extension` as an unpacked extension. Pages that were open before the extension was loaded must be loaded again, because the extension has to be in place before a page's programs start.

After an update of the source, press the reload arrow on the extension's card on the extensions page, and load the open pages again.

When a page uses PUDN, the toolbar icon takes its coloured form, and its popup says why the page was recognised. On a page where a program moves objects, or whose site publishes itself as objects, one click on the toolbar icon opens the Live view at once, in a window of its own that follows the browser tab. On a page that only holds PUDN links, the popup stays and says so, and its button Watch live opens the same window. Another click brings the same window forward. The developer tools do not have to be open, and the extension asks for no further permission. If the tab is closed, the window says that the page is not followed.

The second way is the panel in the developer tools of the browser, under the tab named PUDN.

## The panel

The Live view opens first. It draws the blocks as they move from the sources into the page and on to the readers, with the line width following the speed. A block that was kept is red, one that came second is amber, one that failed its check or was refused is black, and one sent to another reader is blue. The speed of the last two minutes is drawn below the picture, so the Speed chart is part of the Live view and has no tab of its own.

The other views are Overview, which summarises the selected object; Peers, which lists the sources with their states and the requests each has open; Blocks, which draws one cell for each block, or several blocks in one cell for a large object; Files, which lists the files with their progress; and Profiler, which shows when each block was asked for and answered by each source. The wheel looks closer, dragging moves the picture, Pause stops it, Clear starts from the current moment, and Show all fits the whole time into the picture.

When the system asks for reduced motion, the pictures are renewed four times a second and nothing moves between them. The Live view also plays a quiet object again once by itself, slowed down or sped up so that it can be followed, and writes the pace under it. The button Play again plays it once more. A reader who has asked for less motion sees no replay. The list of objects can be sorted. Each object has a column, PUDN object, with the first ten letters of its root, and the Overview shows the whole name. For a site, one line above the list says whether all files of the page are objects, and otherwise names those that are not. The Overview of a site also shows Came from, with how much came from each place. When there are more than eight objects, it can be searched by name or by root. Only the rows in view exist in the page, so a long list stays responsive.

## Watch live

The button asks `page/lookout.js`, the part of the extension that runs beside the page, which passes the question to the inspector with a page event, so that the page can see that it is read.

## Places and reports

The same panel runs in three places: the browser's developer tools, a window of its own opened by the toolbar icon or by Watch live, and the desktop application. The file `panel/bridge/place.js` is the factory of those places, and `panel/bridge/way.js` is the factory of the ways of reading a page. There are three ways: `tools`, used inside the developer tools; `tab`, used by a window of its own, which asks the browser tab for each batch of reports; and `app`, which asks the desktop application that holds the panel. The work kind `engine` is an object of an engine that reports every block. Two report kinds were added: `rest`, when a source has nothing more to do for now, and `dropped`, when a block that was held turned out damaged and is asked for again.

## Saving and opening

Save writes a recording with the names, links and addresses. Save without names writes the timings and sizes only, and that copy is the one to give to somebody else. Its count of files that are not objects is kept, but their names are left out. A recording is a JSON file that holds links and source addresses, so it should be shared with the same care as the links themselves. Open a recording shows a saved recording again.

The file `extension/policy.json` is the schema of the managed policy. Its key `recordings` takes the values `full`, `redacted` or `off`. An organisation sets the value through the management of its browsers, and the value limits what may be saved.

## What is recognised

The extension recognises two kinds of page. A page that uses the JavaScript package reports its downloads, shares and session objects. A site that publishes its pages as objects, and keeps their blocks in a service worker, is read through the blocks it has kept. The extension looks at the names of the caches and at the links of the page, and it reads nothing else of a page that uses no PUDN. A site whose service worker reports what it did is followed block by block, including what happened before the panel opened. The page sends the worker a message with `watch` set to true and an empty `soon` list, through a message port, and the worker answers with the descriptions of its objects and the arrival of each block with its time. A site that does not report is followed by the blocks it has kept.

## Privacy

The extension asks for one permission, storage, and uses it only to read the managed policy. Its content security policy forbids the panel any connection, so the panel sends nothing outside the browser. The extension needs access to pages on http and https addresses, because it must be ready before a page's programs start. The page can see the inspector object that the extension places in it, so a page can detect that the extension is installed.

## Limits

Only the top page is read, not its frames or workers. A session reports totals and not single peers or blocks. The page keeps at most 2000 objects and 20,000 reports of traffic. Older reports are folded into sums, so the totals stay right. The extension is not published in any store, and no certification is claimed.

## Building and testing

`bash packages/devtools/build.sh` makes `dist/pudn-devtools.zip`. The same source gives the same package, and the script prints the SHA-256 of the package. With `ICONS=1` the icons are drawn again from the brand mark, which needs rsvg-convert and magick.

Tests run with `cd packages/devtools && npm test`. They need Node 22, the built `pudn` command, and a browser for the browser part. The environment variable `PUDN_BROWSER` names another browser to use.

The picture the website shows is taken by `picture.mjs`, which runs a real download from four sources on one computer, which two other pages take from in turn. Only the names of the computers are invented. In the browser test, the page handled 1001 objects, one of 1,000,000 blocks with 64 sources, and 20,000 files, and it took about 1000 answers a second. Half of the pictures were drawn within 16.7 ms, and 95 percent within 16.8 ms.
