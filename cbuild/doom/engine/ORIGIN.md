# Engine source

`doomgeneric/` is the source directory of doomgeneric (<https://github.com/ozkl/doomgeneric>) at commit
`e257a09527062bfb986b6e5e0780839b6cbd5b71`, copied without changes. `LICENSE` (GNU General Public License,
version 2) and `README.TXT` come from the same checkout and apply to everything in this folder. The rest of this
repository is under its own licence; an app built from this folder is covered by the GPL.

Left out of the copy: the upstream top-level `README.md`, the Visual Studio solution file and the `screenshots/`
folder. The port does not compile four of the platform files here (`build.sh` lists what it uses) and replaces
them with the files in `../r8/`.
