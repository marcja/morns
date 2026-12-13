# norns-community script survey

Run on 2026-12-13 against `monome/norns-community/community.json` (357 entries, 350 cloned).

Reproduce:

```sh
curl -sL https://raw.githubusercontent.com/monome/norns-community/main/community.json -o community.json
python3 -c "import json;print('\n'.join(e['project_url'] for e in json.load(open('community.json'))['entries']))" > urls.txt
mkdir -p repos
cat urls.txt | xargs -P 12 -I{} sh -c 'n=$(echo {} | sed "s#https://github.com/##; s#/#__#g"); git clone -q --depth 1 --filter=blob:limit=300k {} repos/$n'
python3 -I scan.py repos   # writes scan.json, prints summary
```

`scan.json`: one entry per repo with engines used, engines defined, flags (softcut, crow, grid, ...), SC classes seen, and counts of ELF / .scx files. Patterns are regex heuristics.
