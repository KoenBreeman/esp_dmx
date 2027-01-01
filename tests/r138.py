from pathlib import Path
import tempfile,subprocess,os
root=Path.cwd()
pkg=next(root.parent.glob('*r137_package'))
failed = False
with tempfile.TemporaryDirectory() as temp:
    d=Path(temp)
    (d/'esp_dmx').symlink_to(root)
    (d/'ESPHome_fork').symlink_to(root.parent/'ESPHome_fork_v5-next')
    for cc in ['gcc','clang']:
        os.environ.update(CC=cc,CXX='g++' if cc=='gcc' else 'clang++',ASAN_OPTIONS='detect_leaks=1:halt_on_error=1',UBSAN_OPTIONS='halt_on_error=1')
        b=d/cc
        commands=[['cmake','-S','tests','-B',b,'-DCMAKE_C_COMPILER='+cc,'-DCMAKE_BUILD_TYPE=Debug','-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie','-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined -no-pie'],['cmake','--build',b,'-j4'],['ctest','--test-dir',b,'--output-on-failure'],['python3',pkg/'tools/check_cmake.py',root,cc]]
        commands.extend(['bash',pkg/'tests'/('run_'+name+'.sh'),d if name in ('owner','product') else root] for name in ['inventory','controller_inventory','properties','policy','owner','product'])
        for cmd in commands:
            result=subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
            failed |= result.returncode != 0
            print(cc,cmd[1],result.returncode,result.stdout.decode(errors='replace')[-350:],flush=True)
raise SystemExit(failed)
