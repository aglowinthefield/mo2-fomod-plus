# FOMOD Plus

FOMOD Plus installs configurable mods and identifies optional additions that fit the user's mod setup.

## Language

**Patch suggestion**:
A FOMOD option that qualifies as a potential addition for the current mod setup. A qualifying option can be dismissed from the suggestions list without losing its eligibility when browsing.
_Avoid_: Available patch (as a synonym for a suggestion)

**Turned-off suggestion**:
An option the user deselected during install that now qualifies as a patch suggestion. It uses the same match test as other suggestions, so it is listed in the **section** of its match. Its reason text says that the user turned it off, because some deselections are deliberate.

**Section**:
A block of the Patch Finder list, by what the option matches: "Suggested" (its FOMOD conditions now give Recommended or Required), "All Masters Present" (all masters of one of its plugins are installed) and "Name Matched" (a possible match) and "Missing Masters" (an installed option whose plugin needs a master that is not installed). Each mod shows once, in its highest section.

**Possible match**:
An option with no plugin file and no evaluable condition whose name matches an installed mod by whole words. It is a weak signal and never appears in MO2 notifications.

**New suggestion**:
A suggestion, turned-off suggestion or possible match that qualifies now but did not qualify at the previous successful refresh. Options of a FOMOD that was not recorded at the previous refresh are never new.

**Dismissal**:
A user's choice to hide an option from the suggestions list without removing it from browsing or changing its eligibility. A dismissal stays only while the option's **match** stays the same; when the match changes, the option is a suggestion again. A dismissal stored by an older version has no match and stays until the user restores it. A dismissal can have a note from the user that says why. A dismissal ends when the user later chooses the option in the FOMOD, except a dismissal of an option that was already chosen (an installed option with missing masters).
_Avoid_: Deselection (a choice not to install an option, rather than a choice to hide a suggestion)

**Match**:
What a qualifying option depends on: the plugins of the option whose masters are installed and the mods that supply those masters, or the files of its FOMOD conditions with their states and mods, or the mod whose name matches. A mod "changes" when its name, version or archive changes.

**Restore**:
The removal of a dismissal by the user. The option is a suggestion again if it still qualifies.

**Stale suggestions**:
Previously established patch suggestions whose current eligibility could not be verified because a refresh failed. They describe the last successful refresh, not necessarily the current mod setup.
_Avoid_: Current suggestions, no suggestions (when describing a failed refresh)
