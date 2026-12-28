# ProjectSvenDivision (`SvenDivision.dll`)

<p align="left">
  <strong>English</strong> &nbsp;|&nbsp; <a href="README_CN.md">简体中文</a>
</p>

> **The Division 2 Stylized Frosted Holographic HUD for Sven Co-op (MetaHookSv Client Plugin)**  
> A client-side **MetaHookSv** UI plugin for **Sven Co-op** (Windows x86 / Win32), powered by **RmlUi 6.1 + FreeType 2.13.3 + OpenGL 3.3 Core**, reimagining the in-game interface as a frosted holographic tactical HUD inspired by *Tom Clancy's The Division 2*.
>
> **Client-Side Only · Works on Any Server · Open Bridge · Non-Intrusive**  
> Runs purely on the player's local client with zero server installation required — works out-of-the-box on any vanilla or third-party Sven Co-op server. Automatically unlocks zero-sprite 3D combat feedback and custom server-defined HUD widgets when joining an **Open Bridge**-compatible server.

> [!NOTE]
> **Project Background & Disclosure**  
> - **AI-Written Codebase**: This is an experimental project where virtually all C++, GLSL, and RML/RCSS code was written by **Gemini**. As a result, code structure, conventions, or edge-case handling may not strictly follow standard production practices — thank you for your understanding.  
> - **Origin & Scope**: `ProjectSvenDivision` originally started as a personal client HUD enhancement built for a custom server. Along the way, thinking other players might also enjoy this *Division 2* aesthetic, it was gradually generalized to work cleanly on any vanilla or third-party server. Because some server-oriented extensions (such as the **Server Bridge** UI modules) were retained, a few parts of the plugin may feel slightly unconventional or quirky.

---

## Screenshots

<img width="2560" height="1440" alt="image" src="https://github.com/user-attachments/assets/0b5912ed-a745-483f-94b4-2c366aa9af70" />

---

## 1. Key Features (Current Version: `v0.9.24`)

### 1.1 Universal Client-Side Features (Works on Any Sven Co-op Server)

- **Modular Frosted Main Combat HUD (1P / 3P Adaptive & *Division 2* Motion Physics)**
  - 10 solid white base armor segments + up to 36 live-elastic barcode blue over-armor segments (46 total, zero empty black gap) + adaptive health/armor damage trail velocity + electric-cyan armor-shatter flash.
  - **Reactive HP / AP Tiles & Two-Tier Low-HP Warning**: HP tile flashes red on damage / green on heal; AP tile flashes red on armor loss / cyan-blue on armor gain. At `26%–50%` HP, the top borders, corner brackets, left alert edge, and HP tile breathe softly in SHD amber; at `≤ 25%` HP, the entire cluster escalates to accelerated critical-red breathing + `CRIT` badge.
  - Orange health bar with emerald over-health extension, **native primary & secondary ammo silhouettes** (extracted directly from vanilla & custom weapon `sprites/*.txt` and docked to each cell's bottom-right corner), **auto digit-count font scaling** (preventing `10000+` custom ammo overflow), fire/reload micro-pulse for **primary, secondary (ALT), and single-pool ammo**, L-corner tactical brackets, and 8 built-in **HEV environmental hazard icons** (burn/freeze/shock/drown/gas/poison/rad/acid).
  - **3D Motion Physics**: subtle figure-8 sprint bob, strafe inertia & tilt, jump lag + landing compression, directional hit recoil & damped glitch shake; auto-smooth 1P/3P transition, chatbox dodge, and auto-hide when spectating/dead/in ESC menu.
  - **2×2 Customizable Tactical Grid**: click to cycle `HP` / `AP` / `FL` / `SPD` (with bhop speed-gain tinting) / `PNG` / `CLK` / `MAP` / `FPS` / `WPN` / `$` (Ecco credits) / `NONE`.
- **Custom SDF Crosshair, Ammo Arc, Reload Ring & 0ms Hitmarker**
  - 5 crosshair styles (cross/dot/brackets/circle/T), 7 colors (default white), full control over arm length, thickness, gap, opacity, outline, and movement/fire dynamic spread.
  - 8-position crosshair ammo arc + 360° clockwise reload progress ring + directional damage indicator arc.
  - **0ms Native Hitmarker**: 3 styles triggered instantly from real client signals (`CreateBlood` + `ScoreInfo` + `StudioModel`), automatically excluding medkits and friendly players.
- **Zero-Stutter Multi-Weapon Selector (with Native Sounds), Weapon Card & Pickup Feed**
  - Isolated lightweight RmlUi document (`hud_wpnsel.rml`) with pooled cards & dirty-flag updates; plays authentic Valve/GoldSrc selection sounds (`wpn_hudon` / `wpn_moveselect` / `wpn_select` / `wpn_hudoff`) with in-place detent micro-flash; supports 256 weapon slots, unlimited overlapping slot items, 2–6 column grid layout, native `.spr` silhouette extraction, and **seamless hold-LMB switching** (holding fire while confirming a switch immediately attacks after `Deploy()` without RTT misfires on the previous weapon).
  - **Native Weapon Card** (`sdiv_wpn_card 1`): sleek `282×72dp` card with SHD sweep and staggered `.spr` silhouette settle on switch (automatically shares anchor & defers to server bridge weapon cards when connected to a bridge server).
  - **Pickup Feed**: weapon silhouettes, 1.55s ammo stacking merge, and semantic item color bars.
- **3D World Tactical VFX (Downed Revive Ring & *Division 2* Loot Pillars)**
  - **Downed Teammate 3D Revive Ring** (`sdiv_revive_ring 1`): renders a world-space ground ring beneath downed teammates; holding Medkit RMB smoothly fills the 3.0s emerald revive arc with a completion burst.
  - **3D Volumetric Loot Pillars** (`sdiv_loot_beams 1`): *Division 2* vertical feathered light columns + floating category badges + close-range inspection card with automatic real weapon silhouette extraction (supports both vanilla & unowned third-party/custom weapons via local sprite indexing). Color-coded by tier: **Gold (`HIGH-END`)** = vanilla Sven Co-op weapons, **Coral-Red (`EXOTIC` + SHD Phoenix)** = custom/third-party weapons, **Emerald** = medkits, **Cyan** = armor/HEV, **Silver-White** = ammo (toggleable).
- **Agent Down & Spectator Tactical Strip + Screen Vignette**
  - **AGENT DOWN & Spectator Bar** (`sdiv_spec_hud 1`): frosted bottom-center tactical strip featuring a scrolling anti-aliased ECG monitor (`0 BPM`), live downtime counter, death-cause readout, and up to **3 nearest living allies** with squad-colored diamonds and distances when downed; switches to `ISAC // SPECTATOR FEED` with Main-HUD-style segmented barcode armor & orange/emerald health bars when spectating.
  - **Low-HP / Armor-Shatter Screen Vignette** (`sdiv_vignette 1`): radial crimson pulse at critical health and electric-cyan edge flash on armor break.
- **Native Grenade / Explosive Warning & Hand-Saver AutoJump**
  - **Explosive Warning** (`sdiv_grenade_warn 1`, default 10m): pure client-side real-time detection of live grenades, deployed satchels, incoming RPG rockets, AR grenades, and spores (filters out unpicked ammo/weapon pickups and your own outgoing rockets); displays 3D diamond markers, pulsing shock rings, exact distance in meters, and off-screen edge arrows.
  - **AutoJump** (`sdiv_autojump 0`, OFF by default): hold Space to jump cleanly on landing; automatically pauses in water, on ladders, in noclip, or while typing/in menus.
- **Circular Radar Minimap, 0–32 Player Squad Roster, 3D Anti-Stack Nameplates & Teammate Outlines**
  - **Circular Minimap & Independent Top-Left Info/Notify Rail**: local time-sliced LiDAR wall contours with doorway corner highlights (`25m / 40m / 60m` range presets); circular minimap and the top-left Map/Objective/`HUD_PRINTNOTIFY` rail can be dragged and scaled independently (auto-docked side-by-side by default).
  - **2D Squad Roster**: stable player-index ordering for **`0–32` teammates** (auto-expands leftward into multi-column compact grids above 6 players) with live barcode over-armor, adaptive trails, hit/low-HP/down/revive effects, and 10-color squad diamonds — throttled & flattened for smooth high-FPS combat.
  - **3D Teammate Nameplates & PvP Rogue Markers**: up to 16 players on screen with barcode armor, 3 behind-wall modes, 3 distance modes, automatic vertical anti-stacking, and Dark Zone crimson `ROGUE` tags for PvP hostiles (strictly never shown through walls).
  - **Client-Side Teammate Outlines** (requires `Renderer.dll`): leverages MetaHookSv hardware post-process glow with 10-color squad palette / cyan / SHD orange, range, and thickness controls.
- **Full System UI Takeover (Scoreboard, Dual-State Chat, Menus, Votes, Target Card)**
  - **Tab Scoreboard (`+showscores` & Intermission)**: *Division 2* tactical roster with smooth open/close animations, live server `svc_pings` (`IN_SCORE`) for all players' real Ping & Loss, dynamic `steam_api.dll` binding (zero extra static DLL deps) for Steam avatars and **automatic Steam Friend highlighting** (emerald row tint + green avatar frame + `FRIEND` badge), 32-player scroll, and right-click player dossier menu (copy SteamID/URL/name, open Steam profile, voice mute/`vban`, votekick).
  - **Dual-State Chatbox (`SayText` / `HUD_PRINTTALK`)**: frameless transparent combat stream ↔ smooth frosted expanded panel on `Y`/`U` (60-entry cross-map history, `All / Player / System` tabs, character-level drag selection, double-click word/URL/SteamID, triple-click line, `Ctrl+C` copy, right-click copy menu); seamlessly compatible with `CaptionMod` (auto-restores SourceChat when `sdiv_enable 0`) and native IME candidate windows.
  - **`CTextMenu` & `VoteMenu`**: 2D/3D styles with hold-`Alt` holographic mouse clicking, `plugins.lst` load-order independent compatibility with `CaptionMod`, SHD vote sweep, countdown bar, and choice confirmation highlight.
  - **Crosshair Target Info (Players / NPC / Breakables)**: 4 docking positions (above/left/right of Main HUD or top-left rail) & 2 styles (`Tactical Dossier` / `Mirrored Wing`), synced 3D motion physics, barcode over-armor & real HP/AP readout for players/bots, and 0ms instant zeroing on kill/break.
  - **Notifications / CenterPrint / Map `game_text` (ISAC Banner) / Ecco Credits**: full UTF-8 takeover with position-independent map-name watermark & alternating loop suppression.
- **Bilingual UI, Open-Source Fonts, 4 Custom Profiles & `Home` Free-Drag Customizer**
  - External UTF-8 language packs (`lang/en_US.ini` + `lang/zh_CN.ini`), auto-detected from OS with 0ms live switching.
  - Open-source **Rajdhani (SIL OFL 1.1)** typography + Microsoft YaHei CJK fallback + 64×64 pure-white TGA semantic icon pipeline.
  - **4 Renameable Custom Profiles** (`Home → Profiles`, persisted to `presets.ini`): save/load full HUD layouts & settings with inline UTF-8 renaming (`Ctrl+V` supported) or `sdiv_preset_name <1-4> <name>`.
  - Press **`Home`** (or `sdiv_menu`) for the zero-reflow configuration drawer and live drag-and-drop / scroll-to-scale HUD layout editor (with magnetic snap guidelines).

### 1.2 Open Server Bridge Protocol (Optional, Auto-Enabled on Compatible Servers)

Handshakes automatically via `QueryCvar2("sdiv_proto_ver")` + structured `\x01SDIV|` messages without touching vanilla HUD channels — **100% invisible with zero downloads** for players who do not have the plugin installed:
- **Plug-and-Play Zero-Sprite 3D Combat Feedback (2 Lines of AngelScript)**:
  - Ships with single-file zero-dependency SDK [SvenDivisionBridge.as](sdk/server_bridge/SvenDivisionBridge.as) and ready-to-drop plugin [SvenDivisionBridgePlugin.as](sdk/server_bridge/SvenDivisionBridgePlugin.as). Call `EnableAutoWorldDmg(true)` / `EnableAutoMobHp(true)` for **4-trajectory 3D floating damage numbers** and **144Hz client-interpolated 3D monster HP bars** with **zero `.spr` precaching**.
- **Sandboxed HTML/CSS Template Engine (`WTPL`) + Built-in Combat Prefabs (`WBLK`)**:
  - Server owners can load external `.html` templates (`WidgetTemplateFromFile`) or compose 15 built-in animated prefabs (16-segment boss bars, damage-trail hit cards, 4-tier killstreak counters, rolling kill feeds, etc.) in pure AngelScript without editing any client C++.
  - Includes built-in *Division 2* `.u-*` classes + RmlUi-safe atomic CSS, `{{key}}` / `{{cd:sec}}` 60fps client countdowns, `opt=`/`if=` live toggles, and automatic per-server persistence in `Home → Server Bridge` (`bridge_widgets.ini`).
- **Browser Visual Designer & AI Widget Guide**:
  - Open [tools/widget_studio.html](tools/widget_studio.html) locally in any browser to click-edit elements, drag layout positions on a 16:9 canvas, and export ready-to-run AngelScript; share [sdk/server_bridge/AI_WIDGET_GUIDE.md](sdk/server_bridge/AI_WIDGET_GUIDE.md) with any AI assistant to generate custom server HUD widgets in natural language.

---

## 2. Plugin Load Order & Coexistence

```text
svencoop.exe
  └─ MetaHook.exe
       ├─ StandaloneView.dll      (optional)
       ├─ VGUI2Extension.dll      (optional)
       ├─ Renderer.dll            (recommended: real-time frosted blur & teammate outlines)
       ├─ SvenDivision.dll        ← this plugin
       └─ CaptionMod.dll          (optional: recommended after SvenDivision.dll; auto-compatible)
```

---

## 3. Repository Layout

```text
ProjectSvenDivision/
├── CMakeLists.txt                     # Win32 (x86) + /MT static CRT build config
├── LICENSE                            # MIT License
├── README.md                          # English documentation (default)
├── README_CN.md                       # Chinese documentation (简体中文)
├── sdk/server_bridge/
│   ├── BRIDGE_PROTOCOL.md             # Open Bridge server protocol specification
│   ├── AI_WIDGET_GUIDE.md             # AI guide for authoring sandboxed HTML/CSS widgets
│   ├── SvenDivisionBridge.as          # Zero-dependency AngelScript SDK (3D HP/damage + WTPL/file templates)
│   └── SvenDivisionBridgePlugin.as    # Ready-to-use 2-line 3D HP bar & damage numbers plugin
├── third_party/
│   └── README.md                      # Instructions to fetch RmlUi 6.1 & FreeType 2.13.3
├── assets/svencoop/svendivision/
│   ├── ui/                            # hud_vitals / hud_overlay / hud_wpnsel / hud_menu (.rml & .rcss)
│   ├── lang/                          # en_US.ini / zh_CN.ini bilingual packs
│   ├── icons/                         # 64×64 pure-white TGA semantic icons
│   ├── fonts/                         # Rajdhani open-source font family (SIL OFL 1.1)
│   └── config.default.json
├── src/
│   ├── core/                          # IPluginsV4 entry, hooks, cvars, i18n, vanilla HUD suppressor
│   ├── data/                          # hud_state, usermsg/textmsg hooks, weapon/world/scoreboard trackers
│   ├── adapters/                      # isac_router, system_ui_router, server_bridge (Open Bridge + WTPL)
│   └── render/                        # gl_api, RmlUi renderer, tactical overlay, minimap, 3D HUD, config menu, ui_host
└── tools/
    ├── widget_studio.html             # Single-file browser visual HTML/CSS widget designer
    ├── deploy_local.ps1               # Local one-click deploy to Sven Co-op directory
    └── package_release.ps1            # One-click release zip packager
```

---

## 4. Installation & Uninstallation (Players)

1. Make sure **[MetaHookSv](https://github.com/hzqst/MetaHookSv)** is installed for Sven Co-op (`Renderer.dll` is strongly recommended for real-time frosted glass blur & teammate outlines).
2. Download the latest `ProjectSvenDivision-v0.9.22-win32.zip` from **[Releases](../../releases)** and extract the `svencoop` folder directly into your Sven Co-op root directory:
   - `svencoop/metahook/plugins/SvenDivision.dll`
   - `svencoop/svendivision/`
3. Open `<Sven Co-op>/svencoop/metahook/configs/plugins.lst` and add `SvenDivision.dll` (recommended: **after** `Renderer.dll`, **before** `CaptionMod.dll` if installed).
4. Launch the game and press **`Home`** (or type `sdiv_menu` in console) to customize toggles, scales, language (`sdiv_lang 0/1/2`), and free-drag positions.
5. **Uninstall**: simply remove `SvenDivision.dll` from `plugins.lst` to cleanly restore the vanilla HUD.

---

## 5. Building from Source (Developers — Windows x86 / Win32)

1. Follow [third_party/README.md](third_party/README.md) to place **RmlUi 6.1** and **FreeType 2.13.3** in `third_party/`, and clone **[MetaHookSv](https://github.com/hzqst/MetaHookSv)** headers (passed via `-DMETAHOOKSV_DIR=<path>`).
2. Configure and build with Visual Studio (Win32 / x86) and CMake:

```powershell
cmake -G "Visual Studio 17 2022" -A Win32 -DMETAHOOKSV_DIR="<MetaHookSvPath>" -S . -B build
cmake --build build --config Release --parallel
.\tools\package_release.ps1 -Version "0.9.22"
```

Output: `build/Release/SvenDivision.dll` (static CRT `/MT`, `dumpbin /dependents` strictly depends only on `OPENGL32.dll`, `KERNEL32.dll`, and `USER32.dll`, single export `CreateInterface`).

---

## 6. Console Variables & Commands (`sdiv_*`)

> Most settings can be configured visually in-game via **`Home`** and free-drag mode; the table below is for scripting and troubleshooting.

### 6.1 Combat HUD, Language, Reticle, Weapon Selector & Utilities

| CVar | Default | Description |
|---|---|---|
| `sdiv_enable` / `sdiv_lang` | `1` / `0` | Master toggle / UI language (`0=Auto, 1=简体中文, 2=English`) |
| `sdiv_vitals` / `sdiv_hev_status` | `1` / `1` | Main vitals HUD / HEV environmental hazard icons |
| `sdiv_hide_vanilla` / `sdiv_hide_spec` | `1` / `1` | Suppress vanilla HP/AP/Ammo / Auto-hide while dead or spectating |
| `sdiv_blur` / `sdiv_glass_alpha` | `1` / `0.60` | Real-time frosted blur / Glass background opacity (`0.20–0.90`) |
| `sdiv_tilt_strength` / `sdiv_sway_strength` / `sdiv_glitch_strength` | `1.0` | 3D perspective tilt / Inertia sway / Hit glitch & shatter intensity |
| `sdiv_slots` / `sdiv_spd_color` | `"hp,ap,fl,spd"` / `1` | 2×2 tactical grid modules / `SPD` bhop acceleration tinting |
| `sdiv_crosshair` / `sdiv_xhair_*` | `0` | Custom SDF crosshair toggle & style/color/size/gap/thickness/spread |
| `sdiv_crosshair_ammo` / `sdiv_arc_*` | `1` | Crosshair ammo arc & 360° reload ring + position/color/radius |
| `sdiv_hitmarker` / `sdiv_hitmarker_style` / `sdiv_damage_arc` | `1` / `0` / `1` | 0ms native hitmarker (styles `0–2`) / Directional damage indicator |
| `sdiv_wpn_selector` / `sdiv_wpn_cols` / `sdiv_wpn_card` | `1` / `4` / `1` | Multi-weapon selector / Grid columns (`2–6`) / Native weapon card |
| `sdiv_grenade_warn` / `sdiv_grenade_range` | `1` / `10.0` | Native grenade/RPG explosive warning / Detection radius (meters) |
| `sdiv_autojump` | `0` | Hand-saver AutoJump (default OFF; skips water/ladders/noclip/chat) |
| `sdiv_pickup` / `sdiv_pickup_scale` | `1` / `1.0` | Pickup feed takeover / Scale |

### 6.2 Battlefield Systems & Interface Takeover

| CVar | Default | Description |
|---|---|---|
| `sdiv_minimap` / `sdiv_minimap_lidar` / `sdiv_minimap_range` / `sdiv_rail_*` | `1` / `1` / `1` | Circular minimap / LiDAR wall contour / Range (`0=25m, 1=40m, 2=60m`) / Independent top-left info & notify rail position/scale |
| `sdiv_squad_2d` / `sdiv_squad_max` / `sdiv_squad_scale` | `1` / `4` / `1.0` | 2D squad roster / Max teammates (`0–32`) / Scale |
| `sdiv_squad_3d` / `sdiv_pvp_rogue` / `sdiv_tm3d_*` | `1` / `1` | 3D teammate nameplates / PvP rogue markers / Wall, distance, bars, anti-stack & height offset |
| `sdiv_ally_glow` / `sdiv_ally_glow_*` | `1` | Client-side teammate outlines (requires `Renderer.dll`) & mode/palette/range/thickness |
| `sdiv_scoreboard` / `sdiv_sb_*` | `1` | Tab scoreboard takeover & avatar/vitals/loss/SteamID/scale options |
| `sdiv_chat` / `sdiv_chat_*` | `1` | Dual-state chatbox takeover (drag-select & copy) / Style, lines, fade, font size |
| `sdiv_textmenu` / `sdiv_vote` / `sdiv_notify` / `sdiv_center` | `1` | Menu / Vote / Notify / CenterPrint takeover & styles/scales |
| `sdiv_target_info` / `sdiv_target_pos` / `sdiv_target_style` | `1` / `0` / `0` | Crosshair target info mode / 4-position docking / 2 styles |
| `sdiv_isac` / `sdiv_ecco_credits` | `1` / `1` | Map `game_text` (ISAC banner) takeover / Ecco credits display |

### 6.3 Open Bridge & Debug Commands

Runtime logs are written to `<Sven Co-op>/svencoop/svendivision/svendivision.log`.

| Command / CVar | Default | Description |
|---|---|---|
| **`Home` / `sdiv_menu`** | — | Toggle in-game visual customizer & free-drag layout editor |
| `sdiv_bridge` | `1` | Open Bridge master toggle (auto re-handshakes when toggled live) |
| `sdiv_world_mob_hp` / `sdiv_world_mob_name` / `sdiv_world_mob_height` | `1` / `1` / `10.0` | Bridge 3D monster overhead HP bar / Name / Height offset (`-10 ~ 40 px`) |
| `sdiv_world_dmg_num` / `sdiv_dmg_motion` / `sdiv_dmg_scale` | `1` / `0` / `0.82` | Bridge 3D floating damage numbers / Trajectory (`0–3`) / Font scale |
| `sdiv_reload_ui` / `sdiv_reset_layout` | — | Hot-reload UI & language packs / Reset all native & bridge module anchors |
| `sdiv_test_*` | — | Offline preview triggers (`isac`/`world`/`notify`/`center`/`menu`/`vote`/`chat`/`scoreboard`/`pickup`/`hev`/`damage`/`grenade`/`widget`) |

---

## 7. License & Credits

- Released under the **[MIT License](LICENSE)** (`Copyright (c) 2026 null`).
- Special thanks to the following open-source projects and communities:
  - **[MetaHookSv](https://github.com/hzqst/MetaHookSv)** — Sven Co-op client hook & `IMetaRenderer` framework
  - **[RmlUi](https://github.com/mikke89/RmlUi)** (MIT License) — HTML/CSS-style C++ UI rendering engine
  - **[FreeType](https://freetype.org/)** (FreeType License) — Font rasterization engine
  - **[Rajdhani](https://github.com/itfoundry/rajdhani)** (SIL Open Font License 1.1) — Open-source tactical sans-serif typeface
  - **Gemini** — Core AI author behind this project's codebase
