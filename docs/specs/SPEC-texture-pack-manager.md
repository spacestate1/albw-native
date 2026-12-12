# SPEC: Texture Pack Manager: Henriko Magnifico's HD Pack Without Unzipping by Hand

| | |
|---|---|
| Status | DRAFT rev 2 (2026-12-12): Codex SPEC review applied (section 11). **Blocked on D1:** the in-app download (Phase 2) waits for Henriko Magnifico's OK. Phase 1 (section 5.1) needs no permission and is ready to implement once Sean approves it |
| Base | `master` @ `b08b34d3` (v0.6.0 + #130) |
| Related | README "Texture packs", GitHub #121 (texture-pack start-up log), [SPEC-update-flow.md](SPEC-update-flow.md) (#115: launcher-side networking, SHA-256, zip safety, atomic swap), [AGENTS.md](../../AGENTS.md) sections 1, 2, 3, 5, 6, 7 |
| Decision owner | Sean |

All paths are relative to the repository root; links are written relative to this file. Line numbers
were checked against `b08b34d3` and may drift: when they disagree, go by the named symbol.

## 1. Why

Players who want HD textures today have to:

1. find Henriko Magnifico's download page;
2. pick a version;
3. unzip a 192 MB or 526 MB archive;
4. find the right folder four levels down (`ALBW 4K 2.0b (1080p)/user/load/textures/00040000000EC300`);
5. copy it to a folder whose location depends on the platform.

The competing port, albs ("A Link Between Screens", `gminustwo/albs`), offers the pack from a menu
tab: one click for 4K or 1080p. Sean (2026-12-12) wants something that works roughly the same way.

This port's niche is low-end PCs and handhelds (Steam Deck), so the manager must also:

- pick a pack size that suits the hardware;
- check for disk space first;
- resume interrupted downloads;
- never stall the game.

## 2. Research (2026-12-12)

### 2.1 The packs

Henriko's download portal (`https://portal.henrikomagnifico.dev/`) is a static page. A table in its
script builds each link from `BASE_URL = "https://download.henrikomagnifico.dev"` plus a file name.
For *A Link Between Worlds 4K* it lists one version, **v2.0b** ("Nov 1 2025", changelog at
henrikomagnifico.com), in two files:

| Variant | URL | Size (HTTP `Content-Length`) | Title-folder content (unpacked) |
|---|---|---|---|
| 4K (8x native) | `https://download.henrikomagnifico.dev/ALBW_4K/ALBW%204K%202.0b%20(4K).zip` | 526,066,444 B | 539 files, 494.5 MB |
| 1080p (4x native) | `https://download.henrikomagnifico.dev/ALBW_4K/ALBW%204K%202.0b%20(1080p).zip` | 191,955,611 B | 539 files, 155.6 MB |

How these were measured: `HEAD` requests plus one 1 MiB `Range` read of each file's tail (its zip
central directory). Neither pack was downloaded in full.

- **Server:** Cloudflare (an R2-style public bucket). It answers `Accept-Ranges: bytes` and
  `206 Partial Content` to a `Range` request, so **resuming works**.
- **ETags** are multipart (`"75148de1…-37"`), so they are **not** content hashes.
- **`Last-Modified` is 2026-11-30** for both files, although the portal dates v2.0b to
  2025-11-01. The files were most likely re-uploaded under the same name. **The bytes behind a
  URL can change without the version changing** (this drives D8).
- **No checksums are published** anywhere: the portal, the info page, the setup FAQ
  (`TexturesGuide/ALBW_4K_Setup` wiki) or the Patreon posts. Any SHA-256 we pin is one we
  recorded ourselves.

**The zip layout** (from the central directory; the same in both variants):

- 793 entries: 772 files and 21 folders.
- ZIP32 (no ZIP64 record), methods 8 (deflate) and 0 (stored).
- No flags set: no encryption and no data descriptors.
- All names ASCII; the longest is 99 characters.
- No unsafe path in the current files.

Top-level contents:

- `ALBW 4K 2.0b (<variant>)/user/load/textures/00040000000EC300/`: `pack.json` plus 538 PNGs. This
  is the only part the game needs.
- `ALBW 4K 2.0b (<variant>)/…`: ReShade shaders and presets (`.fx`, `.fxh`, `.ini`) and readmes.
- `ALBW 4K 2.0b (<variant>)/user/load/textures/400 = PAL, 300 = NTSC, 200 = JAP`: a note file.
- `!INSTALL RESHADE HERE FOR IMPROVED VISUALS/`, `Extract the folder to your desktop!!`, and
  `INFO & F.A.Q.url`. The last is a Windows Internet Shortcut, which must never be extracted or
  opened.

The info page says the pack works with the NTSC and PAL games. Only the `…EC300` (US) folder ships;
`native/render/texpack.c` already looks up that folder name.

### 2.2 The terms (critical)

What Henriko publishes:

- **henrikomagnifico.com / texture-packs:** "The texture packs are completely free and
  non-commercial." Game files are not provided. Nothing about redistribution, direct links or
  third-party programs.
- **The ALBW 4K page** (`/zelda-a-link-between-worlds-4k`): installation notes, the ReShade key and
  region support. It links to the portal for the download, to the setup FAQ, to Patreon ("Support
  My Work") and to Discord. Nothing about redistribution, automated downloads or ports.
- **The Wind Waker 4K and Twilight Princess 4K pages (other packs):** "please refrain from
  distributing it outside of this website if possible and link to this page instead." This is a
  polite request about *re-hosting*. It shows his preference: people should come to his page.
- **The portal:**
  - It calls itself "Free public downloads of all Henriko Magnifico 4K HD texture packs".
  - Its HTML loads Google's AdSense script. Whether ads actually show, and what they earn, is
    unknown. A Patreon post the review cited as calling the portal ad-free could not be opened
    (HTTP 403).
  - When a download starts, it shows a "Your download has started! Support my work for free?"
    modal asking people to wishlist his Steam game *DR. MATBEN*.
  - A program that fetches the zip directly **skips the portal page and its support prompt**.
- **`download.henrikomagnifico.dev/robots.txt`:** Cloudflare's default content-signals file (search
  / ai-input / ai-train). It says nothing about downloads by apps.
- **The setup FAQ:** "No game assets, roms, keys, emulators or other associated files are
  distributed with this texture pack." Nothing on apps or ports.
- **Support channels:** Patreon (`patreon.com/henrikomagnifico`, early access for some packs),
  Ko-fi (`ko-fi.com/henrikomagnifico`), and the Steam wishlist request.

**albs:**

- Its README credits the pack: "The ALBW 4K texture pack the TEXTURES tab downloads is Henriko
  Magnifico's; it comes from their server and is not part of A Link Between Screens."
- Its repository, issues, discussions and commit history (`4ffdeb85`, the commit that added the
  feature) show **no permission or arrangement**.
- It surfaces no donation link.
- Its code comment dates the feature to a user request on 2026-12-08.

**Conclusion: the terms are unclear.** Nothing forbids a program from fetching the public file.
But:

- nothing allows it;
- the one stated preference is "link to this page instead";
- an in-app download bypasses his download page and its support prompt (any revenue effect is
  unmeasured).

Following the brief, the automated download is **not built**. It goes to Sean as a blocking
decision (D1). Two things do not hotlink, and the SPEC recommends them for now:

- importing a zip the player downloaded in their own browser;
- opening Henriko's page.

### 2.3 What albs does (behaviour, in our words; albs is GPL-2.0, nothing copied)

- **Where:** a TEXTURES tab in both its launcher and its in-game overlay. The tab lists the
  installed packs (first listed wins; each can be toggled) and has a "Preload textures" switch.
  It also has two buttons: download 4K (526 MB) or 1080p (192 MB). A note recommends 4K for fast
  GPUs and 1080p for a Steam Deck or a slower GPU. Nothing is chosen for the player.
- **Source:** the two v2.0b URLs above, compiled in with their sizes, which serve as the progress
  total when the server sends none. There is no catalog, version check or update notice.
- **Download:**
  - It runs the system `curl` as a child process with a retry count, after a `HEAD` request for
    the size.
  - The zip goes into the user folder's `download/` folder. Any earlier partial file is deleted
    first: **no resume.**
  - There is **no disk-space check** and **no file hash**: integrity rests on TLS and each zip
    entry's CRC-32.
  - A progress bar with Cancel shows downloaded / total MB.
- **Unpack:**
  - Its own zip reader (zlib) extracts **only the US title folder's files**, into a staging folder
    next to the download.
  - It rejects names with `\`, `:`, empty, `.` or `..` segments, and any method other than stored
    and deflate.
  - It checks each file's size and CRC.
  - It writes a marker file naming the source URL. That marker also tells which variant is
    installed.
- **Install:**
  - It renames the staging folder to a fixed pack-folder name in its texture-packs folder. The
    other variant simply replaces it.
  - A same-name folder **without** its marker belongs to the player: the download refuses rather
    than overwrite it.
  - Its own earlier copy is moved aside and then deleted.
  - If the old folder cannot be moved while the game has it open (Windows), the new pack waits as
    a "pending" folder and is swapped in at the next start, before packs are read.
  - The zip and staging are deleted afterwards. Packs load when the game starts.
- **Platforms:**
  - Android, builds without zlib, and Windows without `curl`: the button opens the zip's URL in
    the browser, with a note telling the player which folder to unzip where.
- **Removal / off:** through the general pack list (toggle or delete the folder). There's no
  dedicated "remove download" path.

Where we do better: resume, a pinned hash, a disk check before anything is written, a catalog for
updates, a low-end default, a hand-installed pack never moved, and attribution with support links.
Where albs is simpler: no permission question asked, and a single-process launcher.

### 2.4 What this repo has (audited at `b08b34d3`)

**Pack loading** (`native/render/texpack.c`, `init()`):

- One base folder: `ALBW_TEXTURE_PACK`, else `$XDG_DATA_HOME/albw-port/texture-pack`, else
  `~/.local/share/albw-port/texture-pack`.
- It probes that folder and `[user/][load/][textures/]<title id>` under it for `pack.json`. The
  title ids tried are EC300, EC400, EBF00 and EC200.
- With no `pack.json`, it uses the folder if `tex1_*` files are present (#121).
- `"use_new_hash": true` is required.
- `ALBW_TEXPACK_MAX` shrinks large replacements (2x box filters).
- Decoding is asynchronous off the render thread (`ALBW_NO_ASYNC_TEXPACK` turns that off).
- `init()` runs once: **a new pack takes effect at the next start.**

**Windows** (`windows/loader.c`, `main` → `find_pack_dir`):

- When `ALBW_TEXTURE_PACK` is unset and a `texture-pack` folder sits next to `ALBW.exe`, the loader
  searches it up to 6 levels deep (budget 4000 entries) for `pack.json` or `tex1_*`.
- It then exports the folder it found as `ALBW_TEXTURE_PACK`, because the game under the loader
  can't list folders.

**Android** (`native/platform/android.c`): creates `.local/share/albw-port/texture-pack` as a
group-writable (02775) folder, so a pack can be copied in over USB / adb.

**The #115 machinery that can be reused:**

- **Windows: `windows/update_install.h`, compiled into the outer `ALBW.exe`.**
  - WinHTTP download with an allow-listed redirect resolver (`albw_upd_resolve_redirect`) and
    stall and overall timeouts.
  - Streaming SHA-256 (`albw_sha256_*`).
  - Filesystem helpers: `albw_upd_fs_*` (mkdirs, rename, rm_rf, copy, size).
  - A hardened zip extractor, `albw_upd_zip_extract_ex`:
    - central directory only, CRC-32;
    - zip-slip, symlink and duplicate refusal;
    - an uncompressed budget;
    - zlib, statically linked into `ALBW.exe` by `windows/build_windows.sh`.
  - The per-folder mutex.
- **Pure helpers: `native/platform/update_ui.h`.** `albw_upd_zip_relpath_ok` refuses absolute
  paths, `..`, `.`, empty segments, backslashes, `:`, non-ASCII, trailing dots and spaces, and
  Windows reserved names. Also the cache and prefs `key=value` style, and the temp file + rename
  write (`O_CREAT|O_EXCL`).
- **Linux AppImage: `packaging/appimage/albw-update.sh`.**
  - A `curl` / `wget` fetch with `--proto =https --proto-redir =https`, `-q` / `WGETRC=/dev/null`.
  - `sha256sum` or `shasum -a 256` verification.
  - `mktemp -d` staging on the target's filesystem, `flock` / `mkdir` locks, and signal cleanup.
- **The game:**
  - `update_ui.c`: a launcher-written cache read by the game, and a token-authenticated request
    file (`ALBW_UPD_REQ_FILE_ENV`).
  - The title toast (720 drawn frames, after the first picture), menu rows with arm-then-confirm,
    and `SDL_OpenURL`.

**Gaps:**

1. `ALBW_UPD_ZIP_MAX_BYTES` is 256 MiB, smaller than the 4K zip. The 4096-entry cap fits (793).
2. The extractor takes everything except protected paths, with an optional wrapper-dir strip. A
   pack install needs a *prefix filter* ("only the title folder, flattened") and an
   extension allowlist.
3. The Windows game ELF has no zlib (`qol_plat.c` falls back to stored PNGs); `ALBW.exe` has it.
   The Linux and Android game binaries link `-lz` (`tools/link.sh`).
4. The game has no network code, by design (SPEC-update-flow non-goal). On Linux, AppRun `exec`s
   the game unless self-update is possible (`packaging/appimage/AppRun`). On Windows the outer
   `ALBW.exe` waits for its child for the whole session (`launch_reserved`).
5. No menu row touches texture packs today. `menu.c` sections are File, Display, Screens,
   Controls, Support and Advanced.

## 3. Goals and non-goals

Goals:

1. **No unzipping by hand.** The player picks HD textures in the menu. The pack ends up in place,
   verified, and is used from the next start.
2. **Low-end first:**
   - 1080p by default;
   - a size limit the player can set (`ALBW_TEXPACK_MAX` in the menu);
   - free space checked before any byte is written;
   - resumable downloads;
   - nothing runs on the game's main or render thread;
   - I/O throttled.
3. **A hand-installed pack is never touched:**
   - nothing is written into, moved out of, or deleted from a `texture-pack` folder the player
     made;
   - no symlink or junction is followed when deleting.
4. **Update, remove and switch off** from the menu.
5. **Henriko is credited.** His page and support links are one press away, and his stated
   preference (people come to his page) is respected.
6. **Reuse #115:** the launchers do the networking; the hash, zip safety and atomic install come
   from the shared code. No new dependency.

Non-goals:

- **Hosting, mirroring or bundling the pack.** We never redistribute it (licensing, section 7).
- **ReShade files.** The game has its own filters; the shaders are Citra / Azahar ReShade presets.
- **Hot-swapping a pack while playing.** `texpack.c` caches lookups and decoded textures. The
  pack changes at the next start, with a "Restart now" row (D11).
- **Any pack other than Henriko's ALBW 4K for download.** Import accepts any valid
  `use_new_hash` pack (D9).
- **Network code in the game.** The launchers download, as for updates.
- **Self-update of the catalog in Phase 2** (D8).

## 4. Concepts

- **Hand pack:** whatever `texpack.c` / `find_pack_dir` find today. That is `ALBW_TEXTURE_PACK`,
  the `texture-pack` folder (Linux and Android: `<data>/texture-pack`; Windows: next to
  `ALBW.exe`), or a junction or symlink there. Read-only to the manager, always.
- **Managed root:** `<data>/texture-packs/`. `<data>` is `$XDG_DATA_HOME/albw-port`, else
  `~/.local/share/albw-port`. On Windows that is `%USERPROFILE%\.local\share\albw-port`, since the
  loader sets `HOME`. On Android it is the app's data folder (`android.c`). Its layout:

  ```
  texture-packs/
    .lock                          the root lock: held by whoever touches downloads/, staging or active (5.5.4)
    active                         one line: the folder name in use, or empty (temp + rename)
    albw4k-2.0b-1080p-<n>/         a managed pack ("generation"): pack.json + tex1_*.png, flattened
      albw-pack.ini                marker, written last (id, variant, version, sha256, source, size, files)
      .lease                       held open by every running game that resolved this generation (5.5.4)
    .staging-<random>/             an install in progress (deleted on any failure or at start)
    .trash-<random>/               a generation being deleted by the start-up sweep
    downloads/
      <id>.zip.part                partial download (resume)
      <id>.zip.part.meta           url, expected size and sha256, validator (ETag / Last-Modified)
      <id>.zip                     verified download, deleted after install (D10)
    incoming/                      drop folder: a zip put here is offered for import (Android, any OS)
  ```

  The `active` pointer selects the pack, so an install never renames a folder the game may have
  open. Windows' rename-in-use failure, which albs works around with a "pending" folder, never
  arises.

  `texpack.c` opens each PNG by path the first time the game uploads that texture. So a running
  game keeps needing the generation it resolved at start, until it exits. **No generation is
  moved or deleted while a game that resolved it is running** (the lease, 5.5.4). Update, switch
  and remove only change `active`; the start-up sweep retires the rest.

  **The two roots must not overlap.** Before any write or sweep, the manager resolves the managed
  root and every hand path (`ALBW_TEXTURE_PACK`, `texture-pack`) to their final paths:
  - POSIX: `realpath`;
  - Windows: `GetFinalPathNameByHandleW` on a handle opened with `FILE_FLAG_BACKUP_SEMANTICS`.
  If either contains the other (for example `texture-packs` is a junction into the hand pack, or
  the reverse), the manager refuses every operation. It says why: `texture-packs and your
  texture-pack folder are the same place - the manager is off`.
- **Catalog:** a compiled-in table of known downloads: id, label, version, variant, URL, exact
  size, SHA-256, title-folder unpacked size and file count (5.3).
- **Verified:** a zip whose size and SHA-256 equal a catalog entry. **Unverified:** an imported
  zip that passes the structural checks (6.3) but matches no entry.

**Resolution order at start** (`texpack.c init()`; the loader exports what it found):

1. `ALBW_TEXTURE_PACK` set by the player (tests and power users), as today.
2. Texture packs switched off (`texture_pack off` in `layout.cfg`): no pack at all (D6).
3. A hand pack in `texture-pack` holding a pack: used. The manager shows "Your own pack".
4. The managed pack named by `texture-packs/active`, if its marker is present and valid.
5. None.

So a hand pack always wins (D5). The Windows loader keeps searching `texture-pack` as today. It
exports what it finds as `ALBW_TEXPACK_HAND` instead of `ALBW_TEXTURE_PACK`, so that
`texpack.c` can tell an explicit override from a found folder, and so the off switch can apply to
it.

**A hand pack must really hold a pack:**

- The loader exports `ALBW_TEXPACK_HAND` **only when `find_pack_dir` succeeds.** Today, on a failed
  search, it exports the bare `texture-pack` folder, and the Windows `count_tex_files` returns
  `-1` ("can't tell"), which `texpack.c` takes as "has files".
- On the hand path, `texpack.c` treats `-1` as "not a pack". The explicit `ALBW_TEXTURE_PACK` keeps
  today's behaviour.
- So a `texture-pack` folder holding only the downloaded zip (5.5.2 suggests that drop place)
  doesn't hide the managed pack.

## 5. Design

### 5.1 Phases

| Phase | What | Needs Henriko's OK |
|---|---|---|
| **1** | Catalog, resolution order, off toggle, size-limit row, **Get HD textures** opening Henriko's page, **Install from downloaded zip** (Downloads / `incoming/` scan, then a file dialog), verify, install, remove, first-run hint, credits | **No**: the player downloads in their own browser from his page (his page and its support prompt intact). We only unpack a file the player already has |
| **2** | **In-app download** of the catalog's variants from `download.henrikomagnifico.dev`: resume, progress, cancel, update notice | **Yes (D1)** |
| **3** | Android in-app download, and a remote catalog (D8), if Phase 2 lands and they prove needed | Yes |

Phase 1 alone removes the step players complain about: finding and copying the right folder out of
the zip.

### 5.2 UX

**Menu: `Display` section, a "HD textures" group** at its end (Display already holds the texture
filter row):

| Row | Value | Action |
|---|---|---|
| `HD textures` | `On` / `Off` | Off disables every pack, a hand pack included (D6). Help: "Takes effect when the game restarts." |
| `Texture pack` | `Henriko ALBW 4K 2.0b (1080p)` / `… (unverified)` / `Your own (texture-pack folder)` / `None` | Info. Press: opens the managed or hand folder (`SDL_OpenURL file://`; not on Android) |
| `Get HD textures` | `Henriko's page` (Phase 1) / `1080p, 192 MB` (Phase 2) | Phase 1: opens the ALBW 4K info page and sets a note: "Download the 1080p (or 4K) zip there, then choose Install from downloaded zip". Phase 2: arm, then confirm: "Download 192 MB from Henriko Magnifico's server?" |
| `Quality` | `1080p` / `4K` | Picks the variant for Get / Update. Help text with each variant's sizes and "4K: 4 GB+ video memory; not for Steam Deck" (5.4) |
| `Install from downloaded zip` | `Find` | Lists candidates (5.5.2). One found: "Install ALBW 4K 2.0b (1080p).zip from Downloads?" (arm, confirm). None: SDL file dialog filtered to `*.zip`. Android: "Copy the zip into texture-packs/incoming over USB" |
| progress (only while busy) | `Unpacking 312/539` / `Downloading 41% (79 of 192 MB)` | Press: Cancel (arm, confirm) |
| `Restart to use the new pack` | `Restart` | Shown after an install. The existing Reset game path (`MI_*` reset) |
| `Update to 2.1 (1080p)` | `Update` | Phase 2, when the catalog has a newer version of the installed managed variant. Never for a hand pack |
| `Remove downloaded pack` | `Remove` | Arm, confirm. Managed packs, downloads and staging only. Hidden when nothing is managed |
| `Texture size limit` | `Off` / `2048` / `1024` | Writes `texpack_max` to `layout.cfg` (the same knob as `ALBW_TEXPACK_MAX`; the env var wins). Next start |
| `HD textures by Henriko Magnifico` | `Support` | Opens his ALBW 4K page. Help: "Free and non-commercial. Support him on Patreon or Ko-fi" (D13) |

Rows that cannot work are not shown. On a source build without curl or wget, Phase 2 rows are
replaced by the Phase 1 ones.

**First-run discovery** (D7):

- When:
  - no pack resolves;
  - `HD textures` is On;
  - `texpack.prefs` has no `hint_shown`.
- Then one title-screen toast, reusing the update toast's pill and its frame gate (720 drawn frames
  after the first picture, never during play): `HD textures available - open the menu (Esc / L3) >
  Display`.
- Opening the menu while it is up lands on the `Get HD textures` row.
- `hint_shown=1` is written as the toast starts. It never shows again.
- If the update toast is due on that launch, the hint waits for the next launch (one toast per
  launch).

**Status toasts:** an install, a failure, or a resumed partial download found at start each get the
existing 8 s OSD toast (`ui_osd_toast`). For example: `HD textures installed - restart to use
them` (green) or `HD textures: not enough disk space (need 720 MB, 410 MB free)` (red).

### 5.3 The catalog

A compiled-in table, `native/platform/texpack_catalog.h`: a C array, not a parsed file. It is our
own data: a URL and a hash are facts, the layout is ours.

```c
typedef struct {
    const char *id;            /* "albw4k-2.0b-1080p": folder-safe, unique */
    const char *label;         /* "ALBW 4K 2.0b (1080p)" */
    const char *version;       /* "2.0b" (ordered by albw_tpk_ver_cmp: numeric parts, then letters) */
    int variant;               /* TPK_1080P, TPK_4K */
    const char *url;           /* https only; host must be on the allowlist (6.1) */
    uint64_t size;             /* exact zip size */
    const char *sha256;        /* 64 lowercase hex, recorded by a maintainer (D1, D8) */
    uint64_t unpacked;         /* title-folder bytes: the disk check */
    uint32_t files;            /* title-folder files: a sanity bound */
} TpkEntry;
```

The game itself also reads a text form for tests and for a future remote catalog (Phase 3, D8),
through `albw_tpk_catalog_parse`, in the `key=value` style of `update.cache`:

- one entry per `[id]` section;
- unknown keys ignored;
- size-capped (64 KiB);
- an entry is rejected whole if any field fails validation.

The Phase 2 rows use only compiled-in entries.

**The Phase 1 catalog:**

- It has both v2.0b entries with their sizes and URLs.
- `sha256` stays **empty until D1 is settled**, so Phase 1 recognises them by size and structure
  only, as "unverified".
- With Henriko's OK, a maintainer downloads each variant **once**, records the SHA-256, and
  commits it.
- The next release then shows imported v2.0b zips as verified.

### 5.4 Pack choice for low-end hardware

- **Default variant: 1080p everywhere** (D3). It is 4x native. A Steam Deck screen (1280x800)
  can't show 8x detail. 4K quadruples the PNG decode work, the disk use (495 MB unpacked, against
  156 MB) and the GPU memory.
- **4K is offered** with the help text "for GPUs with 4 GB or more of video memory". It is the
  default only when *all* of these hold:
  - the GL driver reports dedicated video memory of at least 4 GiB
    (`GL_NVX_gpu_memory_info` / `GL_ATI_meminfo`, queried once at menu open on the GL thread;
    absent counts as unknown);
  - not a Steam Deck (`SteamDeck=1` set by Steam, or the DMI product `Jupiter` / `Galileo`);
  - not Android.
  Unknown means 1080p.
- **Texture size limit:**
  - Off by default, as today.
  - The help text recommends `2048` for the 4K pack on GPUs with under 4 GB, and `1024` for
    integrated GPUs that stutter.
  - Without D12's go-ahead nothing is set automatically: shrinking costs CPU at load.

### 5.5 Download, verify and install

One portable engine, `native/platform/texpack_mgr.{h,c}`:

- **Pure and host-tested:** the catalog, the decisions (disk, resume, state), path safety, zip
  planning, the marker, and the `active` pointer.
- **Plus a small filesystem layer:**
  - `tpk_fs_*`: POSIX calls, with Win32 equivalents behind `#ifdef _WIN32` for `ALBW.exe`.
  - It refuses to follow links (6.4).
- **Plus the zip extractor,** moved out of `windows/update_install.h` into
  `native/platform/zip_extract.h` and shared:
  - The Windows updater keeps calling it with its current limits; its existing tests pin that
    behaviour.
  - New parameters: `max_zip_bytes`, `max_entries`, a `prefix` filter (keep only entries under the
    title folder, rebased to its root) and an `allow_ext` list.

Who runs it:

| Step | Windows | Linux AppImage | Source build (Linux) | Android |
|---|---|---|---|---|
| Download (Phase 2) | outer `ALBW.exe`, worker thread, WinHTTP | AppRun background job, `curl` / `wget` | `run.sh` background job (same script) | Phase 3 |
| Verify + install | outer `ALBW.exe` worker (has zlib) | game worker thread (`-lz`) | game worker thread | game worker thread |
| Import (Phase 1) | outer `ALBW.exe` worker | game worker thread | game worker thread | game worker thread (`incoming/`) |

The Windows game ELF can't inflate (no zlib import), and the outer `ALBW.exe` waits for the whole
session anyway. So on Windows the launcher does both. Adding zlib imports to the loader would grow
the ELF's import surface for no gain.

#### 5.5.1 The game ↔ launcher channel (Windows; Linux download)

The #115 pattern, extended:

- **The request:**
  - When it starts the game, the launcher sets `ALBW_TPK_REQ_FILE` and `ALBW_TPK_REQ_TOKEN`
    (fresh random), plus `ALBW_TPK_CAN_DOWNLOAD=1` and/or `ALBW_TPK_CAN_INSTALL=1`, according to
    what it can do.
  - The game writes `texpack.request` (temp + rename) holding the token, `op=scan|download|
    import|remove|cancel`, `id=` (download) or `zip=` (import, an absolute path), and a request
    counter `req=`.
  - `op=scan` asks for the import candidates (5.5.2). It is Windows only: the Downloads known
    folder (`SHGetKnownFolderPath`) is not among the game ELF's imports, so `ALBW.exe` scans. On
    Linux and Android the game scans itself.
- **The launcher's worker** polls the request file's mtime every 1 s (one `stat`).
  - It authenticates the token, deletes the file and acts.
  - **For a download, the URL comes from the launcher's own catalog by `id`**, never from the
    file.
  - Import paths must be absolute, must name a regular file (not a link), and must end in `.zip`.
- **Status:** the launcher writes `texture-packs/status`, `key=value`, via temp + rename, at most
  4 times a second:
  - `state=idle|scanned|downloading|downloaded|verifying|unpacking|installed|failed|canceled`;
  - `done=`, `total=`, `msg=`, `req=` (the counter it answers), `session=` (the launcher's token
    hash, so a status file left by another launch is ignored);
  - after `op=scan`: `state=scanned` and up to 8 candidates as `cand<N>.path=`, `cand<N>.size=`,
    `cand<N>.label=` and `cand<N>.kind=verified-size|unverified`. The game shows them, and the
    player's pick comes back as `op=import zip=<path>`. The launcher re-checks that path against
    its own last scan list; anything else is refused;
  - `state=downloaded` carries `id=`. It is the Linux handoff (below), and a game that sees it
    with a matching `session=` and `id=` starts the install.
  - The game reads it only while the menu's HD group is visible, or once per second while a job
    the game started is running. A failed read keeps the last value.
- **Linux AppImage:**
  - AppRun runs the game as a child whenever the manager is enabled (today it does so only when
    self-update is possible, 5.4.3 of the update SPEC). It also starts a background watcher job
    (`tpk_watch`, in a new `packaging/appimage/albw-texpack.sh`, sourced like `albw-update.sh`).
  - The watcher polls every 2 s while the child lives and only downloads. When the zip is verified
    it renames `<id>.zip.part` → `<id>.zip` and writes `state=downloaded`.
  - The game's worker installs from the verified zip (the same code as import). It **hashes the
    zip again on the handle it extracts from** (the updater's `albw_upd_zip_extract_ex` already
    hashes on the same handle). The watcher's check doesn't count for the install, because the
    file could change between the two processes.
  - The watcher holds the root lock (5.5.4) for the whole download and verification. It releases
    the lock only after writing `downloaded`. The game takes the lock for the install.
  - The watcher exits with the game. An unfinished `.part` is resumed the next time the player
    asks (or at start, per D11's alternative).

#### 5.5.2 Import (Phase 1)

Candidates come from the managed `incoming/` folder, the user's Downloads folder, and the hand
`texture-pack` folder (players often drop the zip there). Downloads is `XDG_DOWNLOAD_DIR` from
`user-dirs.dirs`, else `~/Downloads`; on Windows, `SHGetKnownFolderPath(FOLDERID_Downloads)` in
`ALBW.exe`.

- **Scan:** top level only. File names matching `ALBW*4K*.zip`, or any `.zip` up to 1 GiB. Each
  candidate's central directory (not its data) is read to confirm the structure (6.3); that is a
  few hundred KB per zip.
- **A catalog match** (exact size, then a SHA-256 over the whole file once the player confirms) →
  verified.
- **No match but a valid structure** → install as unverified (D9), after a confirm row:
  `Unverified pack (not a known Henriko release) - install anyway?`.
- **Nothing found:** `SDL_ShowOpenFileDialog`. SDL3 is already linked: on Windows `SDL3.dll`, on
  Linux the portal or zenity, as SDL does it.
- **The zip itself is never moved or deleted** by import. It is the player's file.

#### 5.5.3 Download (Phase 2, blocked on D1)

1. **Lock first:** take the root lock (5.5.4) **before** looking at anything in `downloads/`. Keep
   it through the download, the verification and the handoff. A second launch asking for a
   download while the lock is held is told `Another copy of the game is downloading the pack`.
   Remove and the start-up sweep also need the lock, so they can't delete a transfer that is
   running.
2. **Preconditions:** the catalog entry has a SHA-256; the host is allow-listed; the disk check
   passes (5.5.5).
3. **Resume decision** (`albw_tpk_resume_plan`, pure). Resume only if all of these hold:
   - `<id>.zip.part` plus `.meta` exist;
   - `.meta`'s url, size and sha256 equal the catalog's;
   - the part is shorter than `size`;
   - `.meta` holds a **strong** ETag: quoted, without `W/`. RFC 9110 13.1.5 allows only a strong
     validator in `If-Range`. Henriko's server sends strong ETags today. `Last-Modified` is never
     used for resume.
   - **The part is safe to write.** It is opened without following links (`O_NOFOLLOW`;
     `FILE_FLAG_OPEN_REPARSE_POINT`), and `fstat` on that handle shows a regular file with **one
     link** (`st_nlink == 1`; `nNumberOfLinks == 1`). That way a hard link to a file elsewhere
     can't be appended to or truncated.

   Then request `Range: bytes=<part>-` with `If-Range: <etag>`. Otherwise start over: **unlink**
   the part and meta (never truncate in place), then create a new part with `O_CREAT|O_EXCL`.
4. **Fetch:**
   - Windows: WinHTTP, following the update downloader's rules. Its automatic redirects are off
     (`WINHTTP_OPTION_REDIRECT_POLICY_NEVER`), each `Location` is checked against the allowlist
     by `albw_upd_resolve_redirect` (at most 3), and there are a 30 s stall timeout and other
     timeouts. The overall cap is 60 min instead of 15, because 526 MB over a slow link needs it.
     It writes to the handle opened in step 3.
   - **Linux:** **no automatic redirects.**
     - `curl -q --proto =https --max-redirs 0 --connect-timeout 10 --speed-limit 1 --speed-time 30
       -A 'albw-native/<ver>' -D <headers> --max-filesize <size>`, with `-H 'Range: …' -H
       'If-Range: …'` when resuming. Not `-L`, and not curl's `-C`.
     - wget: `--max-redirect=0`.
     - On a 3xx the script reads `Location`, checks it with the same rule as the Windows
       resolver (https, a host on the allowlist, default port), and asks again, at most 3 times.
       A host off the list gets **no request**, and the download fails.
     - Both run under `nice -n 10` and `ionice -c 3` where available.
   - **A ranged answer is checked before its bytes are kept.**
     - Accepted: exactly one `206` with `Content-Range: bytes <part>-<size-1>/<size>`.
     - A `200` (the file changed) → restart from 0, once.
     - Anything else → fail.
     - On Linux the ranged body goes to its own new file (`<id>.zip.range`, `O_EXCL`). It is
       appended to the part only after the headers are checked. That costs one extra copy of the
       remaining bytes, which is cheap next to a wrong 500 MB download.
     - On Windows the headers are read before the body, so the check comes first.
   - Progress comes from the file size, as `.meta` records it.
5. **Verify:** the size is exact, then the SHA-256 over the whole file (streamed; about 2 to 5 s
   for 526 MB on a low-end CPU, in the worker). On a mismatch, delete the part, the meta and the
   zip:
   - first time: restart from 0 once;
   - second time: fail with "The file on Henriko's server doesn't match the one this version
     knows. Update the game, or download it in your browser and use Install from downloaded zip"
     (the re-upload case, 2.1).
6. **Hand over:** rename it to `<id>.zip`, then install (5.5.4). The install hashes the zip again
   on its own handle.

**Rate and politeness:**

- Only on the player's request; never automatically; never in the background without the menu
  having started it.
- Only one connection, with no parallel ranges.
- At most one automatic retry per request. Phase 2 also never auto-retries more than once a
  minute.
- It identifies as `albw-native/<version>`.

#### 5.5.4 Install (atomic)

1. Lock: the root lock. It is `flock` on `texture-packs/.lock` (or a `mkdir` lock holding its
   owner's pid, taken over when that process is gone, as in `albw-update.sh`), or a named mutex
   keyed to the root's final path on Windows. It is taken by every download (5.5.3), install,
   remove and sweep. A second installer gives up. The overlap check (section 4) runs under it
   first.
2. Plan the zip with `albw_tpk_zip_plan` (pure, over the central directory):
   - find the one folder ending in `user/load/textures/<title id>/` that holds `pack.json`;
   - keep its files; skip everything else (ReShade, `.url`, readmes);
   - apply the extension allowlist (`.png` and `pack.json`) and the caps (6.3).
   It yields a file count and byte total. A catalog entry's `files` and `unpacked` must match
   within 0 (verified) or merely be bounded (unverified).
3. Disk check against the plan (5.5.5).
4. Extract into a fresh `texture-packs/.staging-<random>/`, created with `mkdir` 0700 (a new child of the root, opened
   with `O_NOFOLLOW` and checked not to be a link, 6.4). Every file is created with `O_CREAT|O_EXCL` (`CREATE_NEW` on Windows).
   Rules:
   - CRC-32 per file and the exact size;
   - read and write throttled (5.6);
   - cancel checked between files and every 4 MiB.
5. Check `pack.json` parses and has `"use_new_hash": true`, the same rule as `texpack.c`
   (`json_flag`), so a pack the game would reject is refused here.
6. Write `albw-pack.ini` (id, label, version, variant, sha256 or `unverified`, source
   `download|import:<file name>`, files, bytes, installed epoch), then fsync the files and the
   folder (POSIX).
7. Rename staging → `albw4k-2.0b-1080p-<n>/`. `n` is a counter that avoids any existing name; the
   rename is on the same filesystem. Then fsync the managed root, so the new generation's
   directory entry is durable.
8. Commit `active`. It goes in this order, so a power loss leaves either the old or the new
   pointer, never neither:
   - Write `active.tmp.<pid>` (`O_CREAT|O_EXCL`) and fsync it.
   - Rename it over `active`.
   - fsync the managed root.
   - On Windows: `FlushFileBuffers` on the temp file, then `MoveFileExW(…, MOVEFILE_REPLACE_EXISTING
     | MOVEFILE_WRITE_THROUGH)`. Windows offers no directory fsync, and the old generation is kept
     until a later start in any case (step 9), so a lost rename falls back to a complete pack.
9. **The old generation is not touched now.** The running game, and any other running copy, may
   still open its PNGs (section 4). It is retired by the **start-up sweep**:
   - Each game at start opens `<generation>/.lease` for the session it resolved. It holds a shared
     `flock` on Linux and Android. On Windows it keeps a handle open without `FILE_SHARE_DELETE`.
   - The sweep, under the root lock, looks at every generation that is not `active`. It tries to
     take that lease exclusively (`LOCK_EX|LOCK_NB`; on Windows, `CreateFileW` with share mode 0).
     If it gets it, it renames the generation to `.trash-<random>` and deletes it (6.4). If it
     doesn't, it leaves it for a later start.
   - The sweep also deletes `.staging-*`, stale `active.tmp.*` and `downloads/*.range`.
10. Delete `<id>.zip` (download) per D10. Status `installed`.

**Crash and power-loss safety:**

- Before step 8, `active` still names the old pack (or nothing). The sweep deletes the
  `.staging-*`, or the finished-but-unpointed generation from step 7 (not `active`, not leased).
- After step 8, the new pack is complete, because its marker was synced before the rename. The
  old one is still on disk.
- At start, the game ignores an `active` whose folder lacks a valid marker, and logs it.

#### 5.5.5 Disk space

`albw_tpk_space_check(need, free)`, pure:

- `need = (zip_size - part_size if downloading) + Σ round_up(file_size, cluster) + files × 4 KiB
  (metadata) + 64 MiB margin`.
  - The sum is in checked 64-bit arithmetic over the plan's files. Before the zip is local, it
    uses the catalog's `files` and `unpacked`, with each file assumed to waste one cluster.
  - `cluster` is the volume's allocation unit: `statvfs` `f_frsize`, or
    `GetDiskFreeSpaceW`'s sectors per cluster × bytes per sector.
  - An exFAT SD card with 128 KiB clusters makes a pack of many small files much bigger than its
    byte total.
- The old managed pack is not counted as free space. It is deleted only after the new one is
  active.
- `free` comes from `statvfs` (`f_bavail * f_frsize`) or `GetDiskFreeSpaceExW` on the managed
  root.
- It is checked before the download, again before the extraction (the disk may have filled
  meanwhile), and the plan's exact total is used once the zip is local.
- Message: `Not enough disk space: needs 720 MB, 410 MB free on <volume>`.

| Case | Needs |
|---|---|
| 1080p, download + install | 192 + 156 + 64 = 412 MB |
| 4K, download + install | 526 + 495 + 64 = 1085 MB |
| 1080p, import (zip stays where it is) | 156 + 64 = 220 MB |
| 4K, import | 495 + 64 = 559 MB |

### 5.6 Never stalling the game

- **Threads and processes:**
  - Downloads run in the launcher process: a Windows worker thread at
    `THREAD_PRIORITY_BELOW_NORMAL`, or a Linux background job under `nice`/`ionice`.
  - The game's install worker is a detached low-priority thread (`SCHED_IDLE` on Linux where
    permitted, else `nice` +10 via `setpriority` on the thread id). It never takes the GL context
    or a game lock.
- **I/O throttle:** the extraction sleeps whenever it is ahead of **32 MB/s** written (a
  constant, `ALBW_TPK_IO_MBPS`), measured over 250 ms windows. That bounds the hitch risk on a
  Steam Deck microSD (about 90 MB/s sequential) to a third of its bandwidth. The 1080p pack then
  installs in about 5 s, the 4K one in about 16 s.
- **The game's side** reads the status file at most once a second and only touches small files.
  No pack file is opened by the manager while `texpack.c` could be reading the active pack: a new
  pack goes into a new folder.
- **Shutdown:**
  - The game quitting mid-download stops the Linux watcher (its parent exits) and the Windows
    worker (the process exits). The `.part` stays for a resume.
  - Quitting mid-install leaves a `.staging-*` folder for the next start's sweep.

### 5.7 Updates, removal, off, and the hand pack

- **Updates (Phase 2):** the catalog is compiled in, so a game release that adds `2.1` makes the
  menu show `Update to 2.1 (<variant>)` for an installed managed pack of an older version of the
  same variant. There is no toast (D8): HD textures are optional, and the update toast already
  carries the game update. The update is a normal download and install. The old generation stays
  on disk until a start-up sweep finds it unleased (5.5.4 step 9).
- **Switching variant:** the same as an update. The other variant becomes `active`, and the old
  one is swept later.
- **Removal:** under the lock:
  - write an empty `active` (the 5.5.4 step 8 order);
  - delete `downloads/*`.
  Every generation is then unpointed, and the next start's sweep deletes the unleased ones, so the
  running game keeps its textures until it quits. `incoming/` is the player's, so it is left. A
  hand pack is never touched. The "Restart" row is offered. The menu says `Removed - the files go
  when the game restarts`.
- **Off:**
  - `texture_pack off` in `layout.cfg` (menu row; read by `texpack.c init()`, and by the Windows
    loader for the hand search).
  - Nothing is deleted.
  - `ALBW_TEXTURE_PACK` set explicitly still wins (tests).
- **Hand pack present:**
  - The manager still allows a download or import (into the managed root). The note says
    `Your own pack in texture-pack is used first - move or rename it to use this one`.
  - It never renames the hand folder for the player.

### 5.8 Logging

`texpack:` lines exist today (#121). New lines use the prefix `texpack-mgr:`:

- the resolution chosen at start (`hand`, `managed albw4k-2.0b-1080p-1 (verified)`, `off`,
  `none`);
- every job's start and end (bytes, seconds, outcome);
- sweeps;
- refusals with the reason.

No URL query strings and no user paths beyond the data root are logged.

## 6. Security model

### 6.1 Transport

- **HTTPS only:**
  - WinHTTP with default certificate validation and `WINHTTP_FLAG_SECURE`;
  - curl `--proto =https --proto-redir =https -q`;
  - wget with `--https-only` and `WGETRC=/dev/null SYSTEM_WGETRC=/dev/null`.
  A user `.curlrc` cannot add `--insecure` (the update-flow C1 lesson).
- **Host allowlist:** `download.henrikomagnifico.dev`. Redirects are only followed to allow-listed
  hosts (`albw_upd_resolve_redirect`'s rule, with its own list). Today the server doesn't redirect.
- **The URL is never taken from the request file**: the launcher looks it up by catalog id.
- **Integrity comes from the pinned SHA-256 and the exact size**, not from TLS or the host. No
  download is installed without a pinned hash (Phase 2 refuses entries with an empty `sha256`).

### 6.2 What a tampered local file can do

These files are all in the player's own folders, at the same trust level as the game:

- `texture-packs/status`, `active`, `albw-pack.ini`, `layout.cfg`, `texpack.prefs`, the request
  file.
- Parsers: size-capped, `key=value`, unknown keys ignored.
- `active` must be a single path segment that passes `albw_upd_zip_relpath_ok` and has no `/`.
  Otherwise it is ignored.
- The request file is token-authenticated. Its `zip=` path is only read, never executed, and its
  `id=` is looked up.

### 6.3 Zip safety (shared extractor, pack limits)

**Refused** (the whole zip):

- ZIP64 records, multi-disk archives, encryption (flag bit 0), or methods other than 0 and 8;
- more than **8192** entries;
- a central directory over 8 MiB;
- a zip over **1 GiB**;
- a planned total over **1.5 GiB**, or any one file over **64 MiB**;
- a compression ratio above **200:1** on any entry (a zip bomb; PNG barely compresses);
- symlink entries (Unix mode `S_IFLNK` in the external attributes);
- duplicate names after case folding and the Windows rules (Windows and the Deck's exFAT SD cards
  are case-insensitive);
- a local header that disagrees with the central directory (name length, method, sizes);
- data overlapping another entry or the central directory;
- CRC-32 or size mismatches;
- no `pack.json` in exactly one title folder, or a `pack.json` without `"use_new_hash": true`.

**Skipped** (logged, not extracted):

- anything outside the title folder;
- extensions other than `.png`, plus the file `pack.json`. In particular `.url`, `.exe`, `.dll`,
  `.bat`, `.fx` and `.ini` are never written.

**Path rules:**

- Every kept name, after the prefix is stripped, must pass `albw_upd_zip_relpath_ok`.
- It must be at most two segments deep: Azahar packs may use subfolders.
- Each segment must be under 100 characters.
- The final path is built only by joining the staging root with checked segments. No
  `realpath` / `..` is ever resolved from zip data.

**Files are only ever created inside a fresh staging folder**, with `O_EXCL`, so a planted file or
link at a destination name can't be followed.

### 6.4 Links, junctions and the player's folders

- The manager never writes through, renames or deletes anything under a hand pack path. Players who
  link `texture-pack` to a pack elsewhere (a junction or symlink) get it treated as read only.
- **Deletion is anchored to open handles** (`tpk_fs_rm_tree`), not to paths checked and then
  reused. Then a folder replaced by a link between the check and the descent can't redirect it.
  - **POSIX:**
    - Open each folder with `openat(parent_fd, name, O_DIRECTORY | O_NOFOLLOW)`, and check it
      with `fstat` on that descriptor.
    - Read it with `fdopendir`.
    - Look at each child with `fstatat(…, AT_SYMLINK_NOFOLLOW)` and remove it with
      `unlinkat(parent_fd, …)`. A link is unlinked itself.
  - **Windows:**
    - Open each folder with `FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT`, and
      check its attributes on the handle (`GetFileInformationByHandleEx`, `FileAttributeTagInfo`).
    - Enumerate it through the handle (`FileIdBothDirectoryInfo`).
    - Open each child with `FILE_FLAG_OPEN_REPARSE_POINT`, check it on that handle, and delete it
      by handle (`SetFileInformationByHandle`, `FileDispositionInfoEx`, POSIX semantics). A
      junction or symlink child is deleted as the link itself and never entered.
  - The existing `albw_upd_fs_rm_rf` checks then reuses the path (`lstat` then `opendir`, and
    `GetFileAttributesA` then `FindFirstFileA`). The manager does not reuse it. Hardening the
    updater's copy is logged as a follow-up, outside this SPEC.
- The managed root itself may be a link the player made (for example to another drive): it is
  used as is, **provided it doesn't overlap a hand path** (section 4: both resolved, either inside
  the other → refuse). Only its *children* are created by us and must not be links.
- `active` and the marker are read with `O_NOFOLLOW` where available.

### 6.5 Decoder exposure

`stb_image` already decodes whatever PNGs a hand pack holds. Downloaded packs are hash-pinned, so
they add no new decoder input. Imported unverified packs are the same exposure as a hand pack.
Nothing new is decoded by the manager itself: it never opens the PNGs.

### 6.6 Privacy

A download is one HTTPS connection to `download.henrikomagnifico.dev` (Cloudflare). It sees the
player's IP address, the User-Agent `albw-native/<ver>`, and which file is requested. Nothing else
is sent. It happens only when the player starts it. The README and HOW TO PLAY privacy paragraph
from #115 get one sentence about this.

## 7. Licensing and attribution

- **albs (GPL-2.0)** was read only for its behaviour (2.3). No code, strings, tables or file
  layouts were copied. The clone stayed in a scratch folder and was not built or run.
  - Facts it shares with this SPEC are Henriko's public URLs and file sizes, measured
    independently here.
  - Our layout, catalog format, channel, names and messages are our own.
- **Henriko's pack:**
  - It is never committed, hosted, mirrored or bundled.
  - Downloads (Phase 2, if allowed) come from his server, initiated by the player. Imports use the
    player's own copy.
  - "Free and non-commercial" is respected: nothing about it is sold, and nothing is gated.
- **Attribution:**
  - The menu's credit row and the `Texture pack` row name Henriko Magnifico.
  - The README "Texture packs" section and `windows/HOW_TO_PLAY.txt` say the pack is his, link his
    page, and say it is not part of albw-native.
  - `albw-pack.ini` records the source.
- **Giving back** (D13): the credit row opens his ALBW 4K page, which carries his Patreon, Ko-fi,
  Discord and the portal (with its wishlist prompt for his game). Phase 1's `Get HD textures` also
  sends players to his page. Phase 2 bypasses his portal, so it is part of the D1 conversation
  whether he wants something shown in our UI instead, such as his Steam game or a support line.
- **The 3DS game itself:** unchanged, bring your own copy. The pack contains no game files.

## 8. Test plan

### 8.1 Host, red-first (`platform_standalone`)

The tests go in a new `native/platform/test/texpack_mgr_test.c`, plus `zip_extract_test.c` for the
shared extractor. Zips are generated by the test (a tiny writer in the test file), so no fixture
binaries are needed.

- **Catalog:**
  - The compiled-in table validates: an https URL on the allowlist, `id` safe, size > 0, sha256
    empty or 64 hex.
  - The text form round-trips; junk, oversize, duplicate ids and bad fields are rejected per
    entry.
  - Version order: `2.0b < 2.1 < 2.1a`; the same version is not "newer".
- **Resolution order:** env > off > hand > managed > none. An `active` naming a folder without a
  valid marker is ignored; an `active` with `/`, `..` or junk is ignored.
- **Variant choice:**
  - Deck → 1080p.
  - Android → 1080p.
  - Unknown VRAM → 1080p.
  - 4 GiB dedicated, not a Deck → 4K.
  - A choice the player saved always wins.
- **Disk-space decision:** the table in 5.5.5, the boundary at exactly `need`, and the resume
  credit. **Refusal before any file is created** (the staging root's listing is empty after a
  refusal, through an injected `free_bytes` function). Many small files on a 128 KiB-cluster
  volume: refused, although their byte total fits (review F10).
- **Resume plan:**
  - no part → start;
  - part + matching meta → range from part size;
  - meta for another sha / url / size → restart;
  - part ≥ size → restart;
  - a server answering 200 to a range → restart once, then fail;
  - a weak (`W/`) or missing ETag → restart, never a ranged request (F11);
  - a `206` whose `Content-Range` starts elsewhere, or has another total → its bytes are
    discarded, and the part is unchanged (F11);
  - a part that is a hard link (`nlink` 2) or a symlink → restart by unlink + `O_EXCL`, and the
    other name's bytes are unchanged (F5).
- **Hash verification:** a correct file passes; one flipped byte fails; a wrong size fails before
  hashing; an empty catalog hash refuses a download, and import yields "unverified".
- **Zip extraction safety (zip-slip and friends):** one test per refusal in 6.3:
  - `../x.png`, `/abs.png`, `C:x.png`, `a\..\b.png`, `a/./b.png`;
  - a trailing dot or space, a reserved name (`CON.png`);
  - non-ASCII;
  - a symlink entry;
  - an encrypted flag;
  - ZIP64;
  - entries over 8192;
  - a ratio bomb;
  - a case-colliding pair;
  - a local / central header mismatch;
  - overlapping data;
  - a CRC mismatch;
  - truncation;
  - missing or multiple `pack.json`;
  - `use_new_hash` false.
  Plus skips: `.url`, `.fx`, files outside the title folder. And a planted symlink at a
  destination name inside a pre-existing folder is not followed. That one is impossible by
  construction, since staging is fresh, and the test proves it.
- **Install atomicity:** fault injection after each of steps 4 to 9 (a hook that fails the Nth
  `tpk_fs_*` call), then a "restart" (the sweep and resolution):
  - `active` names either the old complete pack or the new complete pack, never a partial one;
  - no `.staging-*` or `.trash-*` survives the sweep;
  - the old pack's bytes are unchanged until `active` switches.
  - The fs layer records the order of its sync and rename calls. The test asserts step 8's order:
    temp synced → rename → root synced, and the new generation's entry synced before. Real power
    loss can't be simulated on a host, so the order is what is pinned (F4).
- **Generations and leases (F3):**
  - A game holding generation A's lease while B is installed and `active` → A's files all stay
    readable at their old paths.
  - Remove while A is leased → A stays until the lease is gone.
  - The sweep deletes only unpointed, unleased generations, including one finished but never
    pointed at (a crash between steps 7 and 8).
- **Locking (F6):** two "launchers" on one root:
  - the second download is refused while the first holds the lock;
  - Remove and the sweep wait or refuse during a download, and the `.part` is intact;
  - a stale `mkdir` lock whose pid is gone is taken over.
- **The hand pack is untouched:**
  - A tree hash of a hand `texture-pack` folder (with a symlink inside) is identical after
    install, update, remove and a failed install.
  - Removal with a symlink and a junction-like link inside the managed root removes the link, not
    its target.
  - **Roots aliased both ways (F1):** `texture-packs` as a link into the hand pack, and
    `texture-pack` as a link into the managed root (and `ALBW_TEXTURE_PACK` pointing inside it) →
    every manager operation refuses, and the hand tree hash is unchanged.
  - **Race (F2):** a test hook swaps a folder for a link to an outside folder between the parent's
    enumeration and the descent → the outside folder survives.
  - **Zip-only hand folder (F8):** a `texture-pack` holding only the zip (the Windows resolution:
    `find_pack_dir` fails and `count_tex_files` returns -1) → the managed pack is the one
    resolved.
- **Status and request files:**
  - the token is checked; a stale request counter is ignored;
  - `zip=` must be absolute and a regular file, and on Windows it must be one of the last scan's
    candidates;
  - an `id=` not in the catalog is refused;
  - the status parse caps.
  - **Each producer is run against its real consumer (F9):**
    - `op=scan` → `scanned` with candidates → the game's list → `op=import`;
    - the watcher's `downloaded` → the game starts the install, and rehashes the zip;
    - a `downloaded` from another `session=` is ignored.
- **Throttle:** the pure pacing function sleeps the right amount for a given bytes / time.

### 8.2 Bash (`linux_launch` suite)

`tools/tests/appimage_texpack_test.sh` sources `albw-texpack.sh`, with `curl` / `wget` replaced by
a local-file server stub:

- a resume issues `Range` and `If-Range` (strong ETag only), and the body goes to `.range` until
  `Content-Range` is checked;
- **redirects (F7):** a 3xx to an allow-listed host is followed (at most 3); a 3xx to any other host
  fails, and the stub records **zero requests** to it; `-L` is never passed;
- a 200 to a range restarts;
- a wrong hash deletes and fails;
- the `.curlrc` is ignored;
- the watcher stops when the game's pid exits;
- a request with a bad token is refused;
- the URL comes from the catalog, never from the file;
- the disk check refuses before `curl` runs (a stubbed `df`).

### 8.3 Windows

- `update_install_test.c` keeps passing against the moved extractor (no behaviour change for the
  updater).
- The new launcher worker's pure parts are covered by 8.1.
- `bash windows/build_windows.sh`: `imports, all provided`, 0 GL exports. The game ELF gains no
  imports (the worker is in `ALBW.exe`).

### 8.4 Headless (xvfb + llvmpipe, isolated `HOME` / `XDG_*` / `ALBW_*`, offline)

- The first-run hint shows once over the title, never again, and waits a launch when the update
  toast is due.
- `ALBW_QOL_SCRIPT` walks the HD group:
  - Off, then a restart: no pack is resolved (log).
  - Import a generated synthetic pack zip from a fake Downloads folder: installed, then active
    after a restart (the `texpack: replacement textures from …/texture-packs/…` log).
  - Remove.
  - The size limit writes `texpack_max`.
- With a hand `texture-pack` folder present: the managed install leaves it identical, and the log
  shows `hand` wins.

### 8.5 Manual, once, after D1

A maintainer downloads each variant once into a scratch folder through the Phase 2 path. They
record the SHA-256 in the catalog, and check that the installed folder matches a hand install file
for file (names and bytes). One run per variant; no repeated downloads.

## 9. Risks

- **Henriko says no, or doesn't answer.** Phase 1 stands on its own. Phase 2 is then not built.
- **Henriko re-uploads a file under the same name** (it looks like this already happened once: section 2.1). The pinned hash
  then fails. The player is sent to the import path, and the next release updates the hash. A
  remote catalog (D8) would shorten that gap at the cost of another network call.
- **Cloudflare bot protection** could start challenging non-browser clients. The download fails
  cleanly with "Download it in your browser and use Install from downloaded zip".
- **Low disk on a Deck's internal 64 GB model:** the check refuses up front, and the message names
  the amount needed.
- **AppRun supervising the game in more cases** (terminal mode, 5.5.1): the same signal-forwarding
  rules as the update flow. It only applies when the manager is enabled (D2).
- **SDL file dialog availability on Linux** needs an xdg-desktop-portal or zenity. Without one, the
  `incoming/` folder is the fallback, and the row's help text says so.

## 10. Decisions for Sean

Each has a recommendation. Phase 1 can be built on these defaults; Sean can overrule any of them.

- **D1 (BLOCKING): may the game download the pack from Henriko's server?**
  - Options:
    - (a) Ask Henriko first (Discord `discord.gg/zk9Ypke`, or Patreon / Ko-fi messages). Offer to:
      - credit him in the menu and README;
      - link his page and support channels;
      - send the User-Agent `albw-native/<ver>` so he can see or block the traffic;
      - download only on request, with no mirror;
      - show his game or a support line where his portal would have;
      - pin hashes he can update by telling us.
    - (b) Ship Phase 1 only (his page plus import), indefinitely.
    - (c) Do as albs does without asking.
  - **Recommendation: (a), and ship Phase 1 meanwhile.** (c) contradicts his "link to this page
    instead" preference and skips his download page and its support prompt. Contacting him is Sean's
    call.
- **D2: build Phase 1 now?** It needs no permission and removes the manual unzip. **Recommendation:
  yes.**
- **D3: default variant.** **Recommendation: 1080p everywhere**, with 4K preselected only for a
  known ≥ 4 GiB dedicated GPU that isn't a Deck. *Alternative:* always 1080p, or ask every time
  (albs).
- **D4: managed location.** **Recommendation: the per-user data folder**
  (`<data>/texture-packs/`, the same on all platforms). It survives game updates and needs no
  writable install folder. *Alternative:* next to `ALBW.exe` on Windows (portable). That needs the
  updater's protected-path list to grow, and fails under `Program Files`.
- **D5: a hand pack wins over a managed one.** **Recommendation: yes.** It is never touched, and the
  menu says which is in use. *Alternative:* managed wins (surprising for existing users).
- **D6: what "Off" covers.** **Recommendation: all packs, hand included** (the player means "no HD
  textures"); the explicit `ALBW_TEXTURE_PACK` still wins. *Alternative:* managed only.
- **D7: first-run discovery.** **Recommendation:** one title toast, once ever, never during play,
  and deferred when the update toast is due. *Alternative:* no toast, menu only.
- **D8: the catalog's source.** **Recommendation:** compiled in, refreshed with releases; no
  update toast for packs. *Alternative:* a remote `texpacks.json` in this repo, fetched with the
  update check. That is faster to fix after a re-upload, but adds one request per launch.
- **D9: unverified imports.** **Recommendation:** allowed after a confirm, with the full structural
  checks. *Alternative:* verified only, which refuses other people's `use_new_hash` packs and
  every import before D1 brings hashes.
- **D10: keep the zip after install?** **Recommendation:** delete a downloaded zip (saves 192 to
  526 MB on a Deck), and never touch an imported one. *Alternative:* keep it for reinstalls.
- **D11: when a new pack takes effect.** **Recommendation:** next start, with a `Restart` row.
  *Alternative:* live reload (needs a texpack cache flush and GPU texture invalidation; not worth
  it).
- **D12: an automatic size limit.** **Recommendation:** no; a menu row with advice in the help
  text. *Alternative:* auto `2048` for 4K on GPUs under 4 GiB.
- **D13: what "Support" opens.** **Recommendation:** his ALBW 4K info page (it carries Patreon,
  Ko-fi, Discord and the portal), with Patreon and Ko-fi named in the help text. *Alternative:*
  Patreon directly.
- **D14: Android in Phase 1.** **Recommendation:** import from `texture-packs/incoming/` (copied
  over USB, like save sets), installed at start or from the menu. *Alternative:* nothing on Android
  until Phase 3.

## 11. Review log

**Cross-family review.** Codex `gpt-6.2-astra`, high effort, web search on (codex-review
`-Critical`), 2026-12-12, on rev 1. The author (Claude Opus 5.5) checked each finding against the
code and the cited sources. Rev 2 applies them.

| # | Finding | Ruling | Change |
|---|---|---|---|
| F1 | A managed root linked into the hand pack (or the reverse) makes installs and removes write inside the player's pack | Confirmed: rev 1 allowed a linked root and checked only links *inside* it | Both roots resolved and refused when either contains the other (section 4, 6.4); tests both ways |
| F2 | Recursive delete checks a path, then reuses it; a folder swapped for a link in between is entered | Confirmed (`albw_upd_fs_rm_rf`, `windows/update_install.h`: `lstat`→`opendir`, `GetFileAttributesA`→`FindFirstFileA`). Needs a concurrent same-user writer, so medium rather than high | Handle-anchored deletion (`openat`/`unlinkat`; Windows handle checks and delete by handle), 6.4; race test. The updater's copy is a logged follow-up |
| F3 | Moving the old pack away during the session breaks textures not yet loaded, because `texpack.c` opens PNGs by path on demand | Confirmed (`lookup_hashed` builds the path from `g_dir`; misses are cached) | Generations with session leases; update and remove only change `active`; a start-up sweep retires unleased generations (section 4, 5.5.4 step 9, 5.7); tests |
| F4 | The `active` switch isn't durable before the old pack is deleted | Confirmed | A synced temp file, then rename, then the root synced; the old generation always kept until a later start (5.5.4 steps 7 and 8); sync order pinned by test |
| F5 | Resuming can append to or truncate a hard-linked `.part` | Partial: the folder is ours, so it needs a planted link, but the update flow already guards the same case (its finding 1) | `O_NOFOLLOW`, plus one link checked on the handle; restart by unlink + `O_EXCL` (5.5.3 step 3); tests |
| F6 | The lock starts at install, after concurrent downloads or a Remove could damage a transfer | Confirmed | The root lock is taken before `downloads/` is touched and held to the handoff; Remove and the sweep need it (5.5.3 step 1, 5.5.4 step 1); tests |
| F7 | `curl -L` follows redirects to hosts off the allowlist before any check | Confirmed: `--proto-redir` limits only the scheme; the Windows downloader already sets `REDIRECT_POLICY_NEVER` | No automatic redirects on Linux (`--max-redirs 0` / `--max-redirect=0`); each `Location` is checked by the script (5.5.3 step 4); a test with zero requests to the bad host |
| F8 | A `texture-pack` folder holding only the zip would win as a hand pack on Windows | Confirmed: on a failed search `loader.c` exports the bare folder, and `count_tex_files` returns -1 there, which `texpack.c` treats as "has files" | `ALBW_TEXPACK_HAND` only when the search succeeds; -1 is not a pack on the hand path (section 4); test |
| F9 | The channel can't carry Windows import candidates, and `downloaded` wasn't a state | Confirmed | `op=scan` with a `scanned` candidate reply (re-checked on import), the `downloaded` state with `id=` and `session=`, and a rehash on the extracting handle (5.5.1); producer/consumer tests |
| F10 | The space check ignores cluster rounding (exFAT 128 KiB) | Confirmed | Per-file rounding to the allocation unit, plus metadata (5.5.5); test |
| F11 | Resume trusted weak validators and didn't check `Content-Range` | Confirmed (RFC 9110 13.1.5: `If-Range` needs a strong validator) | Strong ETag only; exactly one `206` with the right `Content-Range`, checked before its bytes are kept (5.5.3 steps 3 and 4); tests |
| F12 | D1 stated lost ad revenue as fact | Partial: the portal does load Google's AdSense script (verified in its HTML), but nothing shows whether ads display or what they earn. The Patreon post Codex cited as saying "no ads" returned HTTP 403 and couldn't be checked | Reworded (2.2, 5.1, D1) to: an app bypasses his download page and support prompt; any revenue effect is unmeasured. D1 stays blocking |

**Follow-up outside this SPEC:** harden `albw_upd_fs_rm_rf` in `windows/update_install.h` the
same way (F2). It is the updater's own code.
