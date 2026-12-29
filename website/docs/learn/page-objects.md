---
title: "Pages as objects"
description: "How the pages, styles, scripts, fonts, and search program of this website are published as PUDN objects and read while their blocks arrive."
level: "background"
---

# Pages as objects

Every documentation, tutorial, blog, and reference page of this website is published as a PUDN object. Every other file of the site is an object as well: the style sheets, scripts, fonts, pictures, the feed, the site map, the icons, the list of links loaded ahead, and the search program with its catalogue. An object is a file identified by the digests of its blocks, and its root is the Merkle root that a link carries, as described in [Links](links.md). A reader who holds a descriptor can check every byte of the file against that root.

The build divides a page into blocks of 2048 bytes. The parts that all pages share, which are the opening of the head, the masthead, and the footer, each begin on a block boundary and are padded with spaces to whole blocks. A shared part therefore has the same digest on every page, and a block that appears on two pages is published once under `/blocks/` with its digest as its name. The other files of the site are cut into blocks of 16384 bytes, the constant `FILE_BLOCK` in the build's objects module. A file longer than one mebibyte, such as the film on the watch page, is cut into blocks of 65536 bytes, the constant `LONG_BLOCK` in the same module. A player that skips ahead receives HTTP status 206, made only from the blocks that hold the requested range.

For a page at `/learn/share` the build writes the page itself, a descriptor at `/pages/learn/share.pudn` in the form that `pudn create` writes, and a pack at `/pages/learn/share.pack`. The pack holds the descriptor and only the blocks of that page that no other page shares, so the shared blocks are fetched from `/blocks/` instead. A file such as a style sheet has a descriptor at its own path under `/pages/`, and each of its blocks is published under `/blocks/`.

The script that the site installs in the browser reads these files on later visits. On a first visit the browser receives the ordinary page, because the script is not yet installed. Once the script runs, it takes that page in as an object: it fetches the page's pack, checks its blocks, and keeps them, so the next visit opens from them. The files of that page, such as its style sheets and pictures, are taken in in the same way. A forced reload that goes round the script also receives the ordinary page, and it is taken in the same way. On a later visit the script first fetches the descriptor and checks that its blocks add up to its Merkle root. It then checks each block against its digest and hands the blocks to the browser in order. The reader therefore sees the beginning of the page while the rest is still arriving, in the way that a film can be watched while it downloads. A block that fails its check is taken from another copy, which is the page at its own address, and it is checked again. If an object cannot begin at all, its address is requested in the ordinary way. Blocks the browser already holds from an earlier visit are read from its store, and they cause no request. For files, the script asks for up to six blocks ahead of the one being handed on.

A page that has been kept opens from the device without waiting for the network. The script answers the visit from the kept pack, so the reader sees the page at once, and each block is checked as it is handed over. A reload that asks for a new copy, or a request marked `no-cache`, goes to the network instead. A kept copy that fails its check is replaced by the one fetched from the site.

While a reader reads, the script also keeps ahead the pages that the links in view and one screen below lead to. The links in the header and footer come last. The page under the pointer is kept ahead as well. At most sixteen pages are fetched at a time, at low priority, and nothing is fetched ahead when the reader has asked to save data. A page fetched ahead is checked when it opens, not when it is kept.

Each build names its edition in the script. When a new edition is installed, its script starts, and the kept pages of the old edition are deleted. An open page is told when the new edition holds a different text of it. A notice then offers the reader the new version, and the reader decides whether to open it.

The effect on transfer size was measured by the script `measure.sh` in the website folder, which runs after the build and compresses each published page and its pack with Brotli at level 5. Across 342 pages, a page averages 23181 bytes uncompressed and 4584 bytes compressed. Its pack averages 2898 bytes compressed, which is 37 percent less. The first page of a visit gains nothing, because its ordinary page is sent and its pack is fetched afterwards, and the padding makes the uncompressed page somewhat larger. The footer of each page states how many of its blocks were already present on the device.

A reader can observe this in the browser's network panel on a second page visit. The page's pack appears as one request that ends in `.pack`. Files that the browser does not yet hold appear as requests under `/blocks/`, and the pieces it already holds cause no request.

A reader can also check a page directly. The following commands download a page and its descriptor, and then verify the page against the descriptor.

```bash
curl -o share.html https://pudn-foundation.chrisperezsantiago1.workers.dev/learn/share
curl -o share.pudn https://pudn-foundation.chrisperezsantiago1.workers.dev/pages/learn/share.pudn
pudn verify share.pudn share.html
```

The check confirms that the page matches the descriptor. It does not confirm who published the descriptor, which needs a signature or another route.

The present design has a limit that is stated plainly. The blocks come from the web server that publishes the site or from this browser, and readers do not yet send blocks to each other. A web page cannot join the network as a peer without a local session, as [Limitations](limitations.md) records. The naming of blocks and the checks on them would stay the same when a page can take part, and only the source of the blocks would change.

Some things are not objects. The program that opens objects, `/pages.js`, is served in the ordinary way, and so are the descriptors and blocks that carry the objects. Answers written for one request, such as the page for an address that does not exist, are not objects either, since they have no published content to name. If an object cannot be opened, the reader still receives the file from the server. The search page is answered on the device once its program is kept.
