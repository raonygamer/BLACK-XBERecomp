# Translations, movies and fonts

Keep mod-owned files under `assets/`, list them after `ASSETS` in `blackout_add_package`, and open them relative to the mod's directory.

## Translated text

```json
{
  "keys": {
    "my-mod/strength": "STRENGTH"
  },
  "translations": {
    "fr": { "my-mod/strength": "PUISSANCE" }
  }
}
```

```cpp
#include <blackout/LocalizationAssets.hpp>

return blackout::LocalizationAssets::publish(*api, "assets/translations/menu.json");
```

A key starts with your mod's ID. Use it wherever the SDK takes a menu label, for example as the label of a setting. [Full localization reference](https://github.com/raonygamer/blackout-runtime/blob/main/docs/localization.md)

## Replacing movies

Put MP4 files in `assets/videos/`, each named after the retail movie: `intro.mp4` replaces `d:/videos/intro.xmv`.

```cpp
#include <blackout/MovieFolder.hpp>

return blackout::compatible(api) && blackout::MovieFolder::publish(*api, directory);
```

For other names or folders, register one movie at a time through `blackout::Cinematics`:

```cpp
blackout::ServiceRef<blackout::Cinematics> movies(*api, blackout::CinematicsService);
if (movies)
    movies->registerReplacement(*api, "d:/videos/intro.xmv", "assets/videos/my-intro.mp4", 10);
```

The highest priority wins. Equal priorities are ordered by ascending mod ID.

## Fonts

Mods can register TTF or OTF faces. Ship each font with its redistribution license under `assets/fonts/`. [Font reference](https://github.com/raonygamer/blackout-runtime/blob/main/docs/fonts.md)

## What not to ship

Distribute only files you have the right to share. Retail game files, including extracted audio, textures and movies, stay on the player's disc.

---

[Contents](README.md) · Previous: [Settings and mod data](settings-and-data.md) · Next: [HUD and input](hud-and-input.md)
