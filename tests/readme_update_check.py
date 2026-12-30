# readme_update_check.py <repository>: what the read-mes in the downloads say about going online has to fit the default of
# Settings > Advanced > Check for Updates at Startup (user/settings.cpp). Both SteamOS read-mes said "Nothing is checked
# online unless you press Check for Updates" for as long as the startup check had been on by default (v0.2.4 to v0.2.10).
import os, re, sys
root = sys.argv[1]
settings = open(os.path.join(root, 'runtime/user/settings.cpp'), encoding='utf-8').read()
row = re.search(r'\.label = "Check for Updates at Startup",.*?\.defaultValue = (\w+)', settings, re.S)
assert row, 'no row "Check for Updates at Startup" in settings.cpp'
if row[1] in '01':
    default = {'mw': int(row[1])}
else:  # one tree for both games: Carbon's value first, then Most Wanted's
    both = re.search(r'#ifdef SB_GAME_CARBON\s+constexpr double ' + row[1] + r' = (\d);\s+#else\s+constexpr double ' + row[1] + r' = (\d);', settings)
    assert both, row[1] + ' is defined in a way this test does not know'
    default = {'carbon': int(both[1]), 'mw': int(both[2])}
files = {'mw': ['scripts/steamos/bundle/README.md', 'scripts/steamos/bundle/README-steam-frame.md', 'scripts/windows/zip/README.txt'],
    'carbon': ['scripts/steamos/bundle/README-carbon.md', 'scripts/steamos/bundle/README-carbon-steam-frame.md', 'scripts/windows/zip/README-carbon.txt']}
bad = seen = 0
for game, on in default.items():
    for name in files[game]:
        path = os.path.join(root, name)
        if not os.path.exists(path):
            continue
        text = ' '.join(open(path, encoding='utf-8').read().replace('*', '').split())
        only = re.search(r'Nothing is checked online unless you press', text)
        itself = re.search(r'says when a new\w* (?:one|beta or release) is out, once as it starts', text)
        if on and (only or not itself or 'Check for Updates at Startup' not in text):
            bad += 1; print('FAIL', name, ': the game asks once at each start by default; the text has to say so, and how to turn it off')
        if not on and itself:
            bad += 1; print('FAIL', name, ': the game asks only when Check for Updates is pressed by default; the text says it asks by itself')
        seen += 1
assert seen >= 3, 'the read-mes have moved'
print('readme_update_check: %d read-mes, defaults %s, %s' % (seen, default, '%d wrong' % bad if bad else 'all right'))
sys.exit(bad != 0)
