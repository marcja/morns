# norns-community script survey

Run on 2026-12-13 against `monome/norns-community/community.json` (357 entries, 350 cloned).

Reproduce:

```sh
curl -sL https://raw.githubusercontent.com/monome/norns-community/main/community.json -o community.json
python3 -c "import json;print('\n'.join(e['project_url'] for e in json.load(open('community.json'))['entries']))" > urls.txt
mkdir -p repos
cat urls.txt | xargs -P 12 -I{} sh -c 'n=$(echo {} | sed "s#https://github.com/##; s#\.git\$##; s#/#__#g"); git clone -q --depth 1 --filter=blob:limit=300k {} repos/$n'
python3 -I scan.py repos   # writes scan.json, prints summary
```

The clone step strips a trailing `.git` from the URL. Without that, the 4 URLs that end in `.git` (thebangs, islands, tambla, midi-monitor) clone into `<name>.git` directories, and `scan.py` skips them because it tests `'.git' in dp` as a substring. The published `scan.json` has those 4 repos scanned empty.

`scan.json`: one entry per repo with engines used, engines defined, flags (softcut, crow, grid, ...), SC classes seen, and counts of ELF / .scx files. Patterns are regex heuristics.

Known limits (Phase 1 review):
- `scan.py` has no patterns for `/home/we`, 48000, sysadmin commands or `jack_*`. DESIGN §3 marks those rows as hand counts.
- The engine regex counts commented-out `engine.name` lines and misses dynamically set names, so the no-engine share is about 35%, not 39%.
- The curated `scclasses` list misses common extension UGens (SawDPW, SineShaper, PulseDPW, DPW3Tri, Tartini, Coyote, ...). Resolving each `X.ar/kr/ir` against the SC, sc3-plugins, mi-UGens and portedplugins class libraries is more reliable.
- Per-script `_norns.*` and core-module usage isn't recorded.
