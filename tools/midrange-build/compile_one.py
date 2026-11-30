import json, subprocess, sys, os, shlex
db = json.load(open(os.path.expanduser('~/lumen-build/android-arm64/gen4/compile_commands.json')))
for name in sys.argv[1:]:
    e = next((x for x in db if x['file'].endswith(name)), None)
    if not e: print('no entry', name); continue
    cmd = e.get('command') or ' '.join(e['arguments'])
    args = shlex.split(cmd)
    i = args.index('-o'); args[i+1] = '/tmp/' + os.path.basename(name) + '.o'
    r = subprocess.run(args, cwd=e['directory'], capture_output=True, text=True)
    errs = [l for l in r.stderr.splitlines() if 'error' in l]
    print(f'== {name}: rc={r.returncode}, {len(errs)} error lines')
    print('\n'.join(r.stderr.splitlines()[:80]))
