#!/usr/bin/env bash
# Page logic (index_html.h) in macOS JavaScriptCore with a stub DOM: every tests/page/*_test.js.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/build/page-tests"; mkdir -p "$OUT"
status=0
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
