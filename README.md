# FOMOD Plus for Mod Organizer 2
![wizard](./scanner/resources/wizard.gif)

## Overview
A total rewrite of the FOMOD installer.
Supports all features of the original FOMOD installer, and adds a few new ones.

### Features
- Highlight previously selected options. 
- Select previously installed options (where feasible).
- Filter by mods installed via FOMOD. [Pic](doc/filter.png)
- A Scanner plugin to retroactively mark mods as FOMOD-installed where possible. [Pic](doc/scanner-menu.png)
- A nice wizard hat in the content column to indicate the mod was installed via FOMOD. [Pic](doc/content.png)
- Window sizes and splitter positions persist between mod installs.
- When you install another Nexus file of a page that you already have (for example its patches file), the installer
  offers a mod name of its own (the Nexus file name, for example "Midwood Isle - Patches") instead of the existing
  mod, and does not load the existing mod's choices. Updates and reinstalls of the same file keep the existing mod.
- FOMOD installer window won't block the main MO2 window. No more quitting the installer to check if you installed A, B, or C.
- Optimized image viewer
- The description of each option lists its files: the masters of its plugins, and the files that its FOMOD
  conditions check. Each file shows its source (Creation Club, base game, game folder or the mod) and if it is
  active, inactive or not installed (red). A file that the options you selected in the same FOMOD install shows as
  "installing with this FOMOD" (yellow). Use it to see which Creation Club content an option is for.
- Patch Finder (beta, Tools menu): finds options in FOMODs you installed earlier that now fit your mod setup.
  - After each mod install, a message lists the earlier FOMOD options that the new mod makes useful.
  - Open suggestions show in the MO2 notification area.
  - Sections: "Suggested" (the FOMOD conditions now recommend the option), "All Masters Present" (all masters of a
    plugin of the option are installed) and "Name Matched" (only the option name matches an installed mod).
    Options that you turned off during install are in the section of their match, and their reason says so.
  - "Possible Wrong Install" lists mods that have the files of two different Nexus files of one page (for example
    the main file and its patches file), or that replaced another file of their page. It uses the Nexus file IDs
    that MO2 stores for each mod and each download. "Update" files and newer versions of the same file are not
    listed. Click "Ignore" to hide an entry; it comes back when the files of the mod change.
  - "Missing Masters" lists options you installed whose plugin needs a master that is not installed now, for
    example after you removed a mod that an installed patch needs.
  - "Find Options for Mod..." lists every tracked FOMOD option that names a plugin of an installed mod.
  - "Reinstall Mod" replaces the existing mod, restores your earlier choices, and marks the listed options in
    yellow. The Patch Finder window stays open during the install.
  - Check options in the list, then click a button under the top bar to dismiss them with a preset note
    ("Optional", "Missing Master", "Broken", "Alternate Option", "Mismatch"), or "Dismiss..." to type a note.
  - Right-click an option to dismiss it, with an optional note that says why. A dismissed option comes back by itself when what it matches changes
    (for example an update of the mod that it patches), or when it matches a new mod. If you later choose a dismissed
    option in the FOMOD, its dismissal ends. "Dismissed (N)..." lists
    the dismissed options with their notes. Click a column header to sort by it. There you can restore them and
    edit the notes (double-click an option, or use "Edit Note..."). You can also right-click a dismissed option in "Browse all tracked options"
    to restore it or edit its note.
  - FOMODs with the same Nexus ID but different names (for example a main file and a patches file) are recorded
    apart. When an update replaces a mod and its FOMOD has a new name, the record of the old archive is removed
    (only if the old archive is still in the downloads folder).
  - Run "Rescan" once after an update, so that older FOMOD records get all plugins of each option.
    "New and Changed" unpacks only archives that are not recorded yet or that changed. "All" unpacks every
    archive again. Plugins whose masters are already recorded are not unpacked. The setting `rescan_threads`
    sets how many archives Rescan unpacks at the same time (default 3; set 1 if Rescan is unstable).

### How to Install
1. Unzip the latest release into your MO2 plugins directory.
2. If running for the first time, use the scanner to populate your mods.
3. Install FOMODs as normal and enjoy the new features.

### Future Plans
Since this is a WIP and barely in alpha stages, expect some bugs as things progress. 
Some of my plans, roughly ordered, include:

- [ ] Searchable installation notes (manual input and automatic)
- [ ] Introduce new optional features to the FOMOD XML schema to allow more fun~.

TODO: Icons for each heading

### Troubleshooting

### FAQ



_Tech stuff below_

---
## Developing

Development of this plugin is done within the context of `mob`.
You'll want to follow all setup instructions for `mob` before proceeding.

1. [Set up mob](https://github.com/ModOrganizer2/mob) and all of its requirements.
2. Clone this repository inside the generated `<rootDir>/build/modorganizer-super` directory.
3. Open in your IDE of choice. I prefer CLion and it should be fairly painless.

For current standalone build profiles, dependency setup, packaging, and isolated tests, see [BUILDING.md](BUILDING.md).

### Environment Variables
I recommend setting the following system environment variables to make 
building super seamless:

| Variable  | Example Value                       |
|-----------|-------------------------------------|
| `Qt6_DIR` | `C:\Qt\6.7.1\msvc2019_64\lib\cmake` |


The project builds separate `fomod_plus_installer`, `fomod_plus_scanner`, and optional
`fomod_plus_patch_finder` DLLs.

### Using vcpkg
This repo includes `vcpkg.json` + `vcpkg-configuration.json` pointing at the MO2 registry. With `VCPKG_ROOT`
set and Qt installed locally (Qt is not pulled via vcpkg), you can configure using the vcpkg preset:

```
./build.ps1 -Preset vcpkg
./package.ps1 -Preset vcpkg -SkipBuild
```

That preset expects the standard triplet `x64-windows` and uses the vcpkg toolchain at `%VCPKG_ROOT%`.
Check `MO2_PLUGIN_TARGET_DIR` before building: plugin output may go directly to an MO2 instance.
Packaging produces `package/plugins`, `package/translations`, and `mo2-fomod-plus.7z`.

### Presets
The current names are `default`, `beta`, `vcpkg`, and `beta12`; the convenience scripts default
to `beta12`. See [BUILDING.md](BUILDING.md) for dependency requirements, local overrides,
configuration isolation, and `-NoPatchFinder` / `-SkipBuild` behavior.

<details>
  <summary>Technical Reasons</summary>

  MO2 plugin architecture doesn't support providing multiple C++ plugins in one target. Even if it could,
  `FomodPlusScanner` implements `IPluginTool` which conflicts in inheritence with `IPluginInstaller`. 

  Sorry for the headache!
</details>

## Debugging
To debug:
1. Make sure you are debugging the `fomod_plus_installer` target (unless you're debugging the scanner).
2. Set your target executable to the MO2 executable inside `<mobDir>/install/bin`.

*NOTE* Inside `CMakeLists.txt` you'll see a pair of lines like this:
```cmake
#set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_CURRENT_LIST_DIR}/../../../install/bin/plugins)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "D:/Modding/MO2/plugins")
```
for some reason on my main PC I can't use the `mob`-built MO2 instance to debug without a lot 
of exceptions. This is not the case on my laptop. So if you get lots of exceptions pointing to the 
`mob` dev build, try changing the hardcoded path in that second line to your _real_ MO2 instance.

### NOTE
MO2 upstream dependencies have started migrating to VCPKG and have different builds and sources vs 2.5.2. As such,
have to do some very odd/painful workarounds to build against the stable release. Inside `CMakePresets.json` there's the `DEPENDENCIES_DIR`
variable which you should point to the 2.5.2 sources directory you can download from the MO2 github releases page. 

https://github.com/ModOrganizer2/modorganizer/releases/tag/v2.5.2

They've also consolidated game_gamebryo to [this](https://github.com/ModOrganizer2/modorganizer-game_bethesda) repo. 

## License
This project is licensed under the MIT License.

## Attribution
Much love and appreciation to the authors of the original FOMOD installer. Source can be read [here](https://github.com/ModOrganizer2/modorganizer-installer_fomod)
if curious. Early development of this plugin was heavily influenced by the original codebase, and certain classes were lifted
almost entirely from the original (with modifications and attribution in the file).

<a href="https://www.flaticon.com/free-icons/witch" title="witch icons">Witch icons created by Umeicon - Flaticon</a>
