# Settings and mod data

## A saved options page

`<blackout/ModSettings.hpp>` turns a list into a page of its own under **Options → MOD SETTINGS**:

```cpp
constexpr const char* s_Colours[]{ "AMBER", "GREEN" };
constexpr blackout::ModSetting s_Settings[]{
    blackout::ModSetting::toggle("glow", "GLOW", true),                    // key, label, default
    blackout::ModSetting::range("strength", "STRENGTH", 100, 50, 150, 10, "%"), // default, minimum, maximum, step, suffix
    blackout::ModSetting::choice("colour", "COLOUR", s_Colours),
};
using Settings = blackout::ModSettingsPage<s_Settings>;

// in BlackoutLoad
if (!Settings::publish(*api, "MY MOD", changed))
    return false;
```

| Call | Result |
| --- | --- |
| `Settings::value(row)` | the number, or the index of the choice. Safe from any thread |
| `Settings::enabled(row)` | `value(row) != 0` |
| `Settings::set(row, value)` | saves and applies. `false` if the file cannot be written |
| `Settings::restore()` | returns every row to its default |

The optional third argument of `publish` is a `void (*)(std::size_t row)` called on the menu thread after a change. The array needs static storage: declare it at namespace scope. Keys are lowercase `snake_case`. Keep them stable, since players' choices are saved under them.

`ModSettingsPage` needs Runtime 2.19.0. To add a tab without it, for rows backed by your own values or no rows yet, acquire `blackout::ModSettingsMenuService` from `<blackout/ModSettingsMenu.hpp>` and call `addTab` with a `blackout::SharedOptions` whose rows use the tab's title as their group. Choosing an empty tab, or MOD SETTINGS with no tabs, plays the game's error sound.

## Buttons, status lines and progress

Pages can also hold rows that save nothing. These need Runtime 2.20.0:

```cpp
constexpr blackout::ModSetting s_Settings[]{
    blackout::ModSetting::status("state", "STATE"),     // a line of text
    blackout::ModSetting::action("build", "BUILD CACHE") // a button
};
using Settings = blackout::ModSettingsPage<s_Settings>;

constexpr blackout::ModSettingHooks s_Hooks{ describe, available, activate, progress };

// in BlackoutLoad
Settings::publish(*api, "MY MOD", changed, &s_Hooks);
```

| Hook | Called for | Result |
| --- | --- | --- |
| `void describe(std::size_t row, char* text, std::size_t size)` | buttons and status lines | the text beside the label |
| `bool available(std::size_t row)` | every row | `false` greys the row out |
| `void activate(std::size_t row)` | buttons | runs when the player confirms |
| `float progress(std::size_t row)` | every row | `0` to `1` draws a bar in place of the text, negative none |

Any hook may be null. The structure needs static storage. Hooks run on the menu thread, `describe`, `available` and `progress` every frame the row shows, so return quickly: start long work on a thread of your own, publish its state in atomics and stop it in `BlackoutUnload`.

A screen with its own provider gets the same rows by publishing `blackout::SettingActions` and `blackout::SettingProgress` beside its `SettingValues`.

## Tabs

A long page can be split into tabs. These need Runtime 2.23.0:

```cpp
constexpr blackout::ModSetting s_Settings[]{
    blackout::ModSetting::toggle("glow", "GLOW", true),    // on the mod's page
    blackout::ModSetting::tab("look", "LOOK"),             // a row there that opens LOOK
    blackout::ModSetting::range("strength", "STRENGTH", 100, 50, 150, 10, "%"),
    blackout::ModSetting::tab("sound", "SOUND"),
    blackout::ModSetting::range("volume", "VOLUME", 80, 0, 100, 10, "%"),
};
```

Each tab takes the rows after it, up to the next tab. Rows before the first tab stay on the mod's page, above the rows that open the tabs. A tab marker has a row index like any other, and its key names the page without being saved. Preferences stay one flat object, so moving a row to a tab keeps the player's choice. A tab with no rows is not shown.

A tab added with `ModSettingsMenuService` can hold pages of its own too: publish them as `blackout::SharedOptions` and link each with a `blackout::OptionBranch` from `<blackout/OptionBranch.hpp>`, using `ModSettingsMenu::page(modID, tabID)` as the parent and `menu.shared.<fragment ID>` as the child.

## Rows with a page of their own

A row can keep its value and also open a page of settings, such as an effect that is switched on in place and tuned behind a button. This needs Runtime 2.26.0. Publish `blackout::SettingDetails` from `<blackout/SettingDetails.hpp>` beside the row's `SettingValues`, and declare the page as its own `SharedOptions`:

```cpp
static constexpr blackout::MenuItem pageRows[]{
    { 0, 0, 0, "GLOW", "my-mod/strength", blackout::ControlKind::Value, 1, "my-mod.settings" }
};
static constexpr blackout::SharedOptions page{ "my-mod.glow", "GLOW", 0, pageRows, std::size(pageRows) };

static constexpr blackout::SettingDetails details{ [](int control) -> const char*
{
    return control == 0 ? "menu.shared.my-mod.glow" : nullptr;
} };
return page.publish(*api, "my-mod") && details.publish(*api, "my-mod.settings");
```

While such a row is focused and enabled, the footer offers SETTINGS on the X button of a controller or F on a keyboard (the menu's apply binding; on that row it takes the place of a screen's apply action). Back returns to the row. The page appears nowhere else, so it needs no `OptionBranch`. It works for rows of shared categories and mod settings tabs, not for a custom `OptionScreen`.

## The GRAPHICS preview

From Runtime 2.28.0, DISPLAY > GRAPHICS and the pages under it widen the opening beside the menu into a window with a rendered view of a level, darken the sheets around it, move the options right under a narrower selector, and offer NEXT VIEW in the footer. Option rows keep their size and their values their place, so a row has about two thirds of its usual width there: keep names and values short. From Runtime 2.29.0, in the pause menu the window opens on the game's own world, drawn again while such a page is up: its particles, post effects, other mods' passes and every setting apply, and the world stands still. The title menu, and NEXT VIEW from the pause menu's world, show views Runtime draws itself from the disc's level data, with the multisampling and texture filtering of the game; those show no soldiers, particles or post effects, nor what other mods draw into the world. From Runtime 2.30.0 mods draw into them with a preview pass, described in [Services](services.md#drawing-with-the-renderer). From Runtime 2.29.2 they take the same texture replacements as the game, from texture folders, file tables and sources (LIGHTMAPS among them); from 2.29.5 a change to them reaches the window within a frame or two, and only the textures it touches are made again. From Runtime 2.29.3 DISPLAY opens the window too, in both menus, along with every page under it, and the window closes over a page leaving for one without it. From Runtime 2.29.1, the sheets of the opening stand still while one page gives way to another with the window open on either side: the options slide, and the window widens or narrows once. From 2.29.5 that holds between pages of different layouts too, such as DISPLAY and GRAPHICS in the title menu. A page that is better without the window publishes `blackout::OptionPreview` from `<blackout/OptionPreview.hpp>`:

```cpp
static constexpr blackout::OptionPreview preview{ false };
return preview.publish(*api, "menu.shared.my-mod.settings");
```

The window stays closed on that page and on the pages under it.

## Shared categories

Several mods can fill one category. Treat it as get-or-add: declare it in every mod that adds to it, from its shared definition, without relying on another mod to have done so. Declarations with the same ID merge their rows.

`blackout::GraphicsCategory` in `<blackout/SharedOptions.hpp>` is Options > DISPLAY > GRAPHICS. Use its `Title` as the group of your rows:

```cpp
static constexpr blackout::MenuItem rows[]{
    { 0, 0, 60, blackout::GraphicsCategory.Title, "my-mod/sharpening", blackout::ControlKind::Value, 0, "my-mod.settings" }
};
static constexpr auto category = blackout::GraphicsCategory.options(rows, std::size(rows));
if (!category.publish(*api, "my-mod"))
    return false;
```

`blackout::MonitorCategory` is Options > DISPLAY > MONITOR and is used the same way; it needs Runtime 2.27.0.

A mod that only adds a page below the category still declares it, with `GraphicsCategory.options()`, and links the page with a `blackout::OptionBranch` whose parent is `GraphicsCategory.Screen`. A branch alone does not create its parent. `SharedCategory` needs Runtime 2.25.0.

## Mod data

Acquire `blackout::ModDataService` from `<blackout/ModData.hpp>` and call `visit(*api, context, callback)` to obtain your module’s writable directory. Runtime creates `data/mods/<mod-id>/` under the game directory and uses the module UUID when a short ID is absent or ambiguous. Copy the UTF-8 path inside the callback if you need it later. Use this directory for generated assets and caches. Package immutable assets under the module’s `assets/` directory.

For settings, acquire `blackout::JSONPreferencesService` from `<blackout/JSONPreferences.hpp>`. The service stores `preferences.json` in the same directory. Pass your `ModAPI` to each call. Use `read` with a JSON Pointer to visit a value, or `merge` with a JSON Merge Patch object to update selected keys while preserving other fields. Runtime recognizes preference files from the previous UUID-based location.

For settings shared with existing consumers, the typed `Preferences`, `PreferenceStrings`, `PreferenceTables`, and `PreferenceStringTable` services stage changes in memory. Call `PreferenceFile::save()` to commit them together. Starting with bootstrap ABI 4, Runtime owns these services and stores their values in `data/mods/blackout-runtime/settings.json`. The first launch imports the previous `black.toml`, including nested tables. An existing JSON file takes precedence. Saving merges only changed keys and preserves settings belonging to absent mods. If Runtime cannot read the settings file, it logs the failure and keeps changes in memory for that session.

A custom screen with its own rows and actions uses `blackout::OptionScreen` from `<blackout/OptionScreen.hpp>`. The Gameplay mod's [mission loadout screen](https://github.com/raonygamer/blackout-mods/tree/main/packages/blackout-gameplay) is a short example.

---

[Contents](README.md) · Previous: [Lifecycle and events](lifecycle.md) · Next: [Translations, movies and fonts](translations-and-assets.md)
