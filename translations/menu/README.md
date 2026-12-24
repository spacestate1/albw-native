# The menu's translations

One file per language: `fr`, `de`, `it`, `es`, `ar`, `pt` (Brazil) and `zh` (Simplified Chinese). English is in the code.

**To report a wrong word**, open an issue in any language. Say which language, what the menu shows, and what it should say.

**To correct it yourself:**

1. Edit the `msgstr` line in the `.po` file. Leave `msgid`, `%s` and `%d` as they are. [GLOSSARY.md](GLOSSARY.md) has
   the word for each term, and [STYLE-GUIDE.md](STYLE-GUIDE.md) the tone.
2. Run `python3 tools/gen_menu_lang.py update`, then `python3 tools/gen_menu_lang.py check`.
3. Commit the `.po` file and `native/platform/menu_lang_data.h` together.

`check` names every fault with its line. Keep a text about as long as the English: `tools/run_host_tests.sh` says when a
label or value is too wide for the menu.

**A Chinese character that is not in the font:** `check` says so. Say it in the pull request; a maintainer rebuilds the
font (`tools/gen_menu_font.py`).

If you speak the language and have read the whole file, put your name (or GitHub name) on its `X-Native-Reviewer` line.
