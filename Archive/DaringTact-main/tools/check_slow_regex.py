import json, re, time, os

rules_path = os.path.join(os.path.dirname(__file__), "..", "dist", "translations", "regex_rules.json")
with open(rules_path, 'r', encoding='utf-8') as f:
    rules = json.load(f)

test_strings = [
    'マイページ',
    'ゲーム起動中　12.50％',
    'ローディング中...',
    'ノーマルクエスト',
    'キャラ一覧・強化',
    'お知らせがあります',
    'プレゼントを受け取りました',
    '通信中',
    'Connecting...',
    '1234567890abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'
]

slow_rules = []
for idx, r in enumerate(rules):
    pat = r['pattern']
    try:
        compiled = re.compile(pat)
    except:
        continue
    
    for s in test_strings:
        t0 = time.perf_counter()
        compiled.search(s)
        dt = time.perf_counter() - t0
        if dt > 0.005:
            slow_rules.append((idx, pat, s, dt))

print(f'Total slow rules found: {len(slow_rules)}')
for idx, pat, s, dt in slow_rules:
    print(f'  Rule {idx}: {pat[:50]} on "{s}" took {dt*1000:.1f}ms')
