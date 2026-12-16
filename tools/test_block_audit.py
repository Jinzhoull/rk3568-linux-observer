# 组织 Block 关联审查的板端运行，收集 issue/complete 诊断与原始证据。
"""有界Block审查：先挂聚合探针，后运行专用文件负载；不触碰全局ftrace配置。"""
import argparse
import bisect
import pathlib
import shlex
import subprocess
import time


# 挂载短时审查探针并运行专用文件负载，保存聚合日志及解析后的内核栈。
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--host',required=True); p.add_argument('--remote-dir',required=True)
    p.add_argument('--output',required=True,type=pathlib.Path)
    args=p.parse_args(); args.output.mkdir(parents=True,exist_ok=False)
    ssh=['ssh','-o','BatchMode=yes','-o','ConnectTimeout=5',args.host]
    remote=shlex.quote(args.remote_dir)
    fs=subprocess.check_output(ssh+['stat -f -c %T '+remote]).decode().strip()
    free=int(subprocess.check_output(ssh+['df -k '+remote]).decode().splitlines()[-1].split()[3])
    if fs in ('tmpfs','ramfs') or free<512*1024: raise RuntimeError('IO路径不合要求')
    symbols=subprocess.check_output(ssh+['cat /proc/kallsyms']).decode()
    (args.output/'kallsyms.txt').write_text(symbols)
    table=[]
    for line in symbols.splitlines():
        fields=line.split()
        if len(fields)>=3 and int(fields[0],16): table.append((int(fields[0],16),fields[2]))
    table.sort(); addresses=[entry[0] for entry in table]
    audit=subprocess.Popen(ssh+['cd '+remote+' && exec ./block_audit block_audit.bpf.o 15'],
                           stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    header=audit.stdout.readline()
    if b'Block audit attached' not in header:
        rest=audit.communicate(timeout=10)[0]
        (args.output/'audit.log').write_bytes(header+rest)
        raise RuntimeError('audit加载失败，检查日志')
    try:
        time.sleep(1)
        path=args.remote_dir+'/audit_io_'+str(time.time_ns())+'.bin'
        load=subprocess.run(ssh+['cd '+remote+' && ./validation_load io '+shlex.quote(path)+' 8'],
                            stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=15)
        (args.output/'io.log').write_bytes(load.stdout)
        log=header+audit.communicate(timeout=20)[0]
        (args.output/'audit.log').write_bytes(log)
        if audit.returncode or load.returncode: raise RuntimeError('审查或负载退出失败')
        decoded=[]
        for line in log.decode().splitlines():
            decoded.append(line)
            if line.startswith('stack:'):
                for word in line.split()[1:]:
                    # 查找不大于栈地址的最近符号，用地址差表示函数内偏移。
                    value=int(word,16); index=bisect.bisect_right(addresses,value)-1
                    if index>=0: decoded.append('  '+table[index][1]+'+0x'+format(value-table[index][0],'x'))
        (args.output/'resolved_stacks.txt').write_text('\n'.join(decoded)+'\n')
        print('\n'.join(decoded),flush=True)
        if subprocess.run(ssh+['test -e '+shlex.quote(path)]).returncode==0:
            raise RuntimeError('测试文件未自行删除：'+path)
    finally:
        # 远端探针有15秒硬期限，IO工具有8秒期限；不按进程名杀任何既有服务。
        if audit.poll() is None: audit.communicate(timeout=25)


if __name__=='__main__': main()
