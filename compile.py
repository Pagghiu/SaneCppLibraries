from pathlib import Path
import subprocess, concurrent.futures, sys, time
flags = ' -Wnon-virtual-dtor -Woverloaded-virtual -Werror -Werror=return-type -Wunreachable-code -Wmissing-braces -Wparentheses -Wswitch -Wunused-function -Wunused-label -Wunused-parameter -Wunused-variable -Wunused-value -Wempty-body -Wuninitialized -Wunknown-pragmas -Wenum-conversion -Werror=float-conversion -Werror=implicit-int-float-conversion -Werror=implicit-fallthrough -std=c++14 -fno-rtti -fno-exceptions -fvisibility-inlines-hidden -nostdinc -fvisibility=hidden -fstrict-aliasing -D_DEBUG=1 -O0 -DSC_COMPILER_ENABLE_CONFIG=1 -DSC_TLS_ENABLE_TEST_HOOKS=1 -DSC_TLS_ENABLE_MANAGED_PEM=1 -DDEBUG=1 -DSC_LIBRARY_ROOT=../../.. -DSC_INCLUDE_STD_CPP=0 -DSC_PROVIDE_CPP_RUNTIME_SHIMS=1 -I. -IIncludes -ITests/SCTest'.split()
sdk = '--sdk' in sys.argv
headers = sorted(Path('Includes').glob('SaneCpp*.h'))
units = sorted(Path('Libraries').glob('*/*.cpp'))
if sdk:
    flags.remove('-nostdinc')
    flags.append('-nostdinc++')
    files = headers + units
else:
    excluded = {'SaneCppBuild.h', 'SaneCppHashing.h', 'SaneCppHttpClient.h'}
    files = [h for h in headers if h.name not in excluded]
    files += [Path(name) for name in Path(__file__).with_name('units').read_text().splitlines()]
start = time.monotonic()
def compile_one(path):
    cmd = ['clang++', '-target', 'arm64-apple-macos11', *flags]
    if path.name == 'SaneCppAwait.h':
        cmd += ['-std=c++20', '-DSC_AWAIT_ENABLE_NO_STDLIB_COROUTINE=1']
    if path.suffix == '.h':
        cmd += ['-x', 'c++', '-include', str(path), '-c', '/dev/null']
    else:
        cmd += ['-c', str(path)]
    cmd += ['-o', '/dev/null']
    p = subprocess.run(cmd,stderr=subprocess.PIPE,text=True)
    if p.returncode:
        print(path, next((s for s in p.stderr.splitlines() if 'error:' in s),p.stderr[:120]))
    return not p.returncode
with concurrent.futures.ThreadPoolExecutor(5) as pool:
    passed = [str(f) for f, ok in zip(files,pool.map(compile_one,files)) if ok]
print(f'{len(passed)}/{len(files)} passed in {time.monotonic()-start:.2f}s')
sys.exit(len(passed) != len(files))
