---
title: "Developer tools"
description: "Install the browser developer tools of PUDN and use the PUDN tab to see the blocks, sources, peers and timings of a page."
level: "intermediate"
---

# Developer tools

The developer tools are a browser extension for people who build with PUDN. It shows whether a page uses PUDN and what the page holds: its objects, the sources that supply them, the blocks that have been checked, and the time each step took. The extension reads the page through the JavaScript package and through the service worker of a site that publishes its pages as objects. It changes nothing in the page.

The tools are not listed in any store, so the source must be obtained from the repository at https://github.com/chrismichaelps/pudu-lang-pudn. In a Chromium-based browser, version 111 or later, open the browser's extensions page, turn on developer mode, and load the folder `packages/devtools/extension` as an unpacked extension. A page that was open before the extension was loaded must be loaded again, because the extension has to be in place before the page's programs start. After an update of the source, press the reload arrow on the extension's card on the extensions page, and load the open pages again.

The quickest way to see a page is one click on the toolbar icon, on a page where a program moves objects or whose site publishes itself as objects. The toolbar icon takes its coloured form when the page uses PUDN, and its popup says why. On a page that only holds PUDN links, the popup stays and says so, with the button Watch live, which opens the views in a window of their own, starting with the Live view. The window follows the browser tab, and another click brings the same window forward. The developer tools do not have to be open, and the extension asks for no further permission. If the tab is closed, the window says that the page is not followed.

The second way is the tab named PUDN in the developer tools of the browser. Open the developer tools of a page and choose that tab. The same panel also runs in the PUDN desktop application, under View > Developer Tools, where it shows the traffic of the application's own engine. This website can be examined in either browser way, because its pages and files are objects, as [Pages as objects](page-objects.md) describes.

## The views

The Live view opens first. It draws the blocks as they move from the sources on the left into the page, and on to the takers on the right. The width of each line follows the speed of that flow. A block that was kept is drawn in red, a block that came second is drawn in amber, a block that failed its check or was refused is drawn in black, and a block sent to another reader is drawn in blue. A speed chart of the last two minutes lies below the picture.

The Overview summarises the selected object. The Peers view lists the sources with their states and the requests each has open. The Blocks view draws one cell for each block, and a large object places several blocks in one cell. The Files view lists the files of the object with their progress. The Profiler shows, for each source, when each block was asked for and when it was answered, so that the slowest answers can be found. The wheel looks closer, dragging moves the picture, and the list of objects can be sorted. When there are more than eight objects, the list can be searched by name or by root.

## Recordings

The panel can keep what it shows. Save keeps the names, the links and the addresses. Save without names keeps the timings and the sizes only, and that copy is the one to give to somebody else. Open a recording shows a saved recording again.

Organisations can limit what may be saved. The managed policy of the extension has the key `recordings`, which takes the values `full`, `redacted` or `off`. The value `full` allows everything the panel shows, `redacted` allows timings and sizes without names, links and addresses, and `off` allows nothing to be saved. The panel sends nothing over the network.

## Limits

Only pages that use the PUDN JavaScript package, or that are published as objects, are seen. The Live view shows the moment 0.4 seconds in the past, because reports arrive in batches. When the system asks for reduced motion, the pictures are renewed four times a second and nothing moves between them.
