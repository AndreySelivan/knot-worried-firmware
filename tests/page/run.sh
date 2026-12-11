#!/usr/bin/env bash
# Page logic (index_html.h) in macOS JavaScriptCore with a stub DOM: every tests/page/*_test.js.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/build/page-tests"; mkdir -p "$OUT"
status=0
# Every id once in the page (static markup and the id="..." literals the script writes): a repeated id makes
# getElementById return the wrong element (3.5.13: the channel summary went into the hidden History table).
if ! python3 - "$ROOT" <<'PY'
import re,sys,collections
s=open(sys.argv[1]+'/firmware/central/src/app/index_html.h').read()
d=[i for i,n in collections.Counter(re.findall(r'\bid="([A-Za-z][\w-]*)"',s)).items() if n>1]
print('ids: '+('repeated '+', '.join(d) if d else 'each once'))
old=[t for t in ('voltage ADC','current ADC','e-mails you') if t in s]  # 3.6.1: old Status line and e-mail promise gone
if old: print('old texts on the page: '+', '.join(old))
sys.exit(1 if d or old else 0)
PY
then status=1; fi
for t in "$ROOT"/tests/page/*_test.js; do
  name="$(basename "$t" _test.js)"
  python3 - "$ROOT" "$t" "$OUT/$name.js" <<'PY'
import sys
root,test,out=sys.argv[1],sys.argv[2],sys.argv[3]
page=open(root+'/firmware/central/src/app/index_html.h').read().split('<script>')[1].split('</script>')[0]
open(out,'w').write(open(test).read().replace('PAGE_SCRIPT',page))
PY
  res=$(osascript -l JavaScript -e "ObjC.import('Foundation');var s=\$.NSString.stringWithContentsOfFileEncodingError('$OUT/$name.js',4,null).js;try{eval(s)}catch(e){'ERROR '+e}")
  echo "$name: $res"
  [[ "$res" == *" 0 failures" ]] || status=1
done
exit $status
