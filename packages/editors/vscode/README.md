# PUDN files for Visual Studio Code

This extension gives `.pudn` files the PUDN language and shows the PUDN eye as their icon. A `.pudn` file is a descriptor: strict JSON that names an object, its files, and the digests of its blocks. The grammar in `syntaxes/` colors the structure of that JSON, and `language-configuration.json` sets the brackets and comments for the editor.

## Install

The extension is not published to a marketplace. To install it from this folder, open the Command Palette, run "Developer: Install Extension from Location...", and choose the folder `packages/editors/vscode`. Reload the window when Visual Studio Code asks.

## Icons

The extension sets its own icon for the file type. An icon theme that gives `.pudn` files an icon of its own takes precedence over it, and so does an icon theme that turns off icons for file types.
