# VCS Anniversary Mods

Plugins and tools for **GTA Vice City Stories – 20th Anniversary Edition** (the fan-made 64-bit PC port, `gta_vcs.exe`), built on top of [gtavcs20-plugin-loader](https://github.com/0xcds4r/gtavcs20-plugin-loader).

DISCLAIMER : I am not a developer, just an enthusiast of the GTA universe...so I use AI to help me create these mods. My apologies to anyone who is anti-AI.

*Version française plus bas.*

| Plugin | What it does |
|---|---|
| **minimap** | Rectangular GTA V–style minimap (configurable ratio/size/border) + **GPS route** drawn on the minimap *and* on the pause-menu map, to the waypoint or the current mission target. |
| **lodlights** | Port of the [Project2DFX](https://github.com/ThirteenAG/III.VC.SA.IV.Project2DFX) ideas: distant street-lamp coronas, synchronized distant traffic lights, light pools on the ground under far lamps, distant traffic (head/tail lights moving along the road network at night), police-helicopter searchlights. |
| **limits** | Limit adjuster (idea of [III.VC.SA.LimitAdjuster](https://github.com/GTAmodding/III.VC.SA.LimitAdjuster)): bigger engine pools (peds, vehicles, objects, dummies, buildings, nodes) and 8× bigger render lists (the game does not bound-check them). |
| **drawdistance** | Model draw distance beyond the menu maximum, ped/car spawn distance, non-LOD detail distance. |
| **density** | More peds / cars, higher caps, more ped models loaded at once (more variety). |
| **events** | Random street events: crazy drivers, police chases, street fights, road rage. |

Tools (`tools/`):

- `make_lodlights.py` – builds `plugins\lodlights.dat` (needed by **lodlights**) from your own game's IDE/IPL files.
- `make_neon_timecyc.py` – generates a "neon Vice City" `TIMECYC.DAT` from your original one, with a longer view distance.
- `radio_perso.ps1` – custom radio: MP3 player station or replace a station with your own MP3.

No game files are included in this repository.

## Install

1. Install the plugin loader: copy its `libmpg123-0.dll` next to `gta_vcs.exe` after renaming the original to `libmpg123-0-orig.dll` (see the [loader README](https://github.com/0xcds4r/gtavcs20-plugin-loader#install)).
2. Copy the plugins you want from `bin/` into `<game>\plugins\`.
3. For **lodlights**, generate the light data once (Python 3):
   ```
   cd "<game folder>"
   python path\to\tools\make_lodlights.py
   ```
   This writes `plugins\lodlights.dat`.
4. Start the game. Each plugin writes its `.cfg` (commented, in French) and a `.log` in `plugins\` on first launch. Edit the `.cfg` and restart to tweak it; `0` disables most features.

Back up your game folder before installing anything.

### Neon timecyc (optional)

```
python tools\make_neon_timecyc.py "<backup of original Data folder>" "<game>\Data"
```
It reads `TIMECYC.DAT` and `TIMECYCPSP.DAT` from the first folder and writes the modified ones to the second. Keep a copy of the originals.

## Main settings

- `minimap.cfg`: `ratio` (1.0 = square, 1.6 ≈ GTA V), `size`, `border`, `gps`, `gps_width`
- `lodlights.cfg`: `max_dist`, `size`, `brightness`, `traffic`, `pools`, `pool_brightness`, `distant_traffic`, `distant_cars`, `searchlights`; the log prints FPS and time per effect every 10 s
- `limits.cfg`: pool sizes (`Peds`, `Vehicles`, `Objects`…), `VisibleEntityPtrs`
- `drawdistance.cfg`: `scale`, `spawn`, `detail`
- `density.cfg`: `ped`, `car`, `ped_max`, `car_max`, `ped_models`, `ped_swap_frames`
- `events.cfg`: `interval_min/max`, `distance`, weight of each event

## Build

Visual Studio 2022 (x64 C compiler): run `build_msvc.bat`; DLLs go to `build\`.

## Notes

- Supported game builds: the original release build and **fast_fix2** (the debug build, also supported by SkyGfx). On fast_fix2 the plugins use fixed addresses and check the bytes they patch first; on the release build every patch is found with byte signatures. On another build a feature disables itself (see its `.log`) instead of patching the wrong place.
- `limits`: saves made with more vehicles/peds than the original limits may not load once the plugin is removed.
- Known port quirk (not caused by these mods): the save/load menu may look broken; clicking around the middle of the screen still works.

## Credits

- Plugin loader and headers in `include/`: [cds4r / gtavcs20-plugin-loader](https://github.com/0xcds4r/gtavcs20-plugin-loader) (MIT).
- Feature ideas: Project2DFX by ThirteenAG, Open Limit Adjuster by the GTAmodding team. No code from those projects is used; everything was re-implemented for this engine.

---

## Français

Plugins et outils pour **GTA Vice City Stories – 20th Anniversary Edition** (portage PC 64 bits), basés sur le [plugin loader](https://github.com/0xcds4r/gtavcs20-plugin-loader).

- **minimap** : minimap rectangulaire façon GTA V + **GPS** sur la minimap et sur la carte du menu pause.
- **lodlights** : portage de Project2DFX : lampadaires et feux tricolores visibles de loin, flaques de lumière, trafic lointain la nuit, projecteurs des hélicos de police.
- **limits** : limit adjuster (pools et listes de rendu agrandis).
- **drawdistance** : distance d'affichage, d'apparition et des objets détaillés.
- **density** : plus de piétons et de voitures, plus de variété.
- **events** : événements aléatoires dans la rue.

Installation : installe le plugin loader, copie les DLL de `bin\` dans `<jeu>\plugins\`, et pour **lodlights** lance `python tools\make_lodlights.py` depuis le dossier du jeu. Chaque plugin crée son fichier `.cfg` commenté au premier lancement. Fais une sauvegarde du dossier du jeu avant d'installer.

Versions du jeu prises en charge : la version release d'origine et **fast_fix2** (celle que demande SkyGfx). Sur une autre version, chaque fonction se désactive d'elle-même (voir son fichier `.log`) au lieu de patcher au mauvais endroit.
