#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""launch.py —— 启动 Grim Dawn 并注入对应位数的 gda dll。
路径全部来自同目录 launcher.cfg（可改），没有则用内置默认。
用法: python launch.py [x86|x64]     (默认 x86)
被 run_and_inject.bat / run_and_inject-x64.bat 调用。"""
import os, sys, time, subprocess, configparser

HERE = os.path.dirname(os.path.abspath(__file__))
CFG = os.path.join(HERE, 'launcher.cfg')

DEF = {
    'game_x86': r'D:\Game\grimdawn.Build.24619876\Grim Dawn.exe',
    'game_x64': r'D:\Game\grimdawn.Build.24619876\x64\Grim Dawn.exe',
    'dll_x86': os.path.join(HERE, 'gda_x86.dll'),
    'dll_x64': os.path.join(HERE, 'gda_x64.dll'),
    'injector': r'D:\Game\grimdawn.Build.24346246\工具\inject_gdassistant.py',
    'wait_settle': '6',
    'wait_process': '40',
}

cp = configparser.ConfigParser()
cp.read(CFG, encoding='utf-8-sig')
cfg = dict(DEF)
if cp.has_section('launcher'):
    for k in DEF:
        if cp.has_option('launcher', k):
            v = cp.get('launcher', k).strip()
            # relative paths resolve against this directory
            if k in ('dll_x86', 'dll_x64', 'injector') and v and not os.path.isabs(v):
                v = os.path.join(HERE, v)
            cfg[k] = v

arch = sys.argv[1] if len(sys.argv) > 1 else 'x86'
if arch not in ('x86', 'x64'):
    print('[X] 参数只能是 x86 或 x64'); sys.exit(2)

GAME = cfg['game_x86'] if arch == 'x86' else cfg['game_x64']
DLL = cfg['dll_x86'] if arch == 'x86' else cfg['dll_x64']
INJ = cfg['injector']
NAME = 'grim dawn.exe'

sys.path.insert(0, os.path.dirname(INJ))
import inject_gdassistant as inj

def pick_running():
    for pid, a in inj.find_processes(NAME):
        if a is (arch == 'x64'):
            return pid
    return None

def main():
    if not os.path.isfile(DLL):
        print('[X] 找不到 %s （先 bash build.sh %s 编译）' % (DLL, 'all' if arch=='x86' else arch))
        return 1
    inj.enable_debug_privilege()

    # 先看游戏是否已在运行：在运行就直接注入，不再校验/启动游戏 exe
    pid = pick_running()
    if pid:
        print('[*] %s 位游戏已在运行 (pid=%d)，直接注入' % (arch, pid))
    else:
        if not os.path.isfile(GAME):
            print('[X] 找不到游戏 %s （改 launcher.cfg 的 game_%s）' % (GAME, arch))
            return 1
        print('[+] 启动游戏: %s' % GAME)
        subprocess.Popen([GAME], cwd=os.path.dirname(GAME))
        deadline = time.time() + float(cfg['wait_process'])
        while time.time() < deadline:
            pid = pick_running()
            if pid:
                break
            time.sleep(0.5)
        if not pid:
            print('[X] 超时没等到 %s 位游戏进程' % arch)
            return 1
        print('[+] 进程出现 pid=%d，等 %ss 让模块加载...' % (pid, cfg['wait_settle']))
        time.sleep(float(cfg['wait_settle']))

    ok = inj.inject(pid, DLL, want_target_64=(arch == 'x64'))
    if ok:
        print('[+] 完成。日志见 gda.cfg 指定的 log 文件')
    return 0 if ok else 1

if __name__ == '__main__':
    sys.exit(main())
