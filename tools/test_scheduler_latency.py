# 组织板端调度延迟验证与日志收集；命令行参数指定目标和实验模式。
"""真实板端短时验证：独立目录/端口、仅停止自身进程，保留原始JSONL和诊断证据。

默认仍执行第二轮idle/CPU/recovery；第三至第五轮加 --io-test --network-test。
控制组可用 --idle-only --no-block-tcp。控制组不是“无任何eBPF”。
"""
import argparse
import json
import pathlib
import select
import shlex
import socket
import subprocess
import struct
import sys
import time
from dataclasses import asdict
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]))
from dashboard.diagnosis_engine import DiagnosisEngine
from dashboard.metric_parser import parse_metric,MetricParseError,histogram_percentile


# 合并同阶段的各窗口直方图，用总样本数计算加权均值和分位数。
def distribution(values):
    hist=[sum(item["histogram"][i] for item in values) for i in range(26)]
    count=sum(hist)
    maximum=max((item["max_us"] for item in values if item["max_us"] is not None),default=None)
    return dict(windows=len(values),samples=count,
                avg_us=sum(item["avg_us"]*item["sample_count"] for item in values if item["sample_count"])/count if count else None,
                p50_us=histogram_percentile(hist,count,maximum,50),
                p95_us=histogram_percentile(hist,count,maximum,95),max_us=maximum,histogram=hist,
                quality_bad_windows=sum(item.get("quality_ok") is False for item in values),
                last_diagnostics=values[-1].get("diagnostics_cumulative") if values else None)


# 启动板端负载，在本机接收指标，按阶段保存原始采样、诊断与汇总。
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host",required=True)
    parser.add_argument("--remote-dir",required=True)
    parser.add_argument("--port",type=int,default=15000)
    parser.add_argument("--seconds",type=int,default=25)
    parser.add_argument("--workers",type=int,default=8)
    parser.add_argument("--switch-workers",type=int,default=0,
                        help="额外有界stress-ng pipe切换负载，默认不启用；验证唤醒等待而非只有CPU忙循环")
    parser.add_argument("--cpu-nice",type=int,default=0)
    parser.add_argument("--switch-nice",type=int,default=0)
    parser.add_argument("--output",default="build/round2_validation")
    parser.add_argument("--idle-only",action="store_true")
    parser.add_argument("--no-block-tcp",action="store_true")
    parser.add_argument("--io-test",action="store_true")
    parser.add_argument("--network-test",action="store_true")
    args=parser.parse_args()
    if (not 1<=args.seconds<=30 or args.workers<1 or not 0<=args.switch_workers<=8 or
            not -10<=args.cpu_nice<=19 or not -10<=args.switch_nice<=19):
        parser.error("短测seconds须为1..30，workers须为正整数")
    output=pathlib.Path(args.output)
    output.mkdir(parents=True,exist_ok=False)
    (output/"invocation.json").write_text(json.dumps(vars(args),ensure_ascii=False,indent=2))
    ssh=["ssh","-o","BatchMode=yes","-o","ConnectTimeout=5","-o","StrictHostKeyChecking=yes",args.host]
    remote_dir=shlex.quote(args.remote_dir)
    # 记录本脚本启动的 SSH 进程、远端 PID、可执行文件和日志名称。
    processes=[]
    summaries={}
    engine=DiagnosisEngine()
    client=None
    pending=b""
    test_file=args.remote_dir+"/io_probe_"+str(time.time_ns())+".bin"
    environment=subprocess.check_output(ssh+[
        "uname -a; zcat /proc/config.gz | grep -E 'CONFIG_(BPF|TRACEPOINTS|DEBUG_INFO_BTF|NET_NS|VETH|NET_SCHED|KPROBES)'; "
        "cd {} && sha256sum observer *.bpf.o validation_load; stat -f -c %T .; df -k .".format(remote_dir)],timeout=8)
    (output/"environment.txt").write_bytes(environment)
    if args.io_test:
        fs=subprocess.check_output(ssh+["stat -f -c %T "+remote_dir],timeout=8).decode().strip()
        free=subprocess.check_output(ssh+["df -k "+remote_dir],timeout=8).decode().splitlines()[-1].split()[3]
        if fs in ("tmpfs","ramfs") or int(free)<512*1024:
            raise RuntimeError("IO测试必须位于空间足够的真实块设备文件系统")

    # 启动一条远端命令，记录真实 PID 和预期可执行文件，供结束时核对。
    def launch(command,expected_exe,label):
        process=subprocess.Popen(ssh+["cd {} && echo $$ && exec {}".format(remote_dir,command)],
                                 stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
        pid=process.stdout.readline().decode().strip()
        if not pid.isdigit(): raise RuntimeError("无法获取{} PID：{}".format(label,pid))
        processes.append((process,int(pid),expected_exe,label))
        return process,int(pid)

    # 读取 Agent 的 CPU ticks、内存、线程数和板端 uptime，供阶段前后比较。
    def snapshot(pid):
        result=subprocess.check_output(ssh+[
            "cat /proc/{}/stat; grep -E 'VmRSS|Threads' /proc/{}/status; cat /proc/uptime".format(pid,pid)],timeout=8).decode().splitlines()
        auxv=subprocess.check_output(ssh+["cat /proc/{}/auxv".format(pid)],timeout=8)
        # auxv 的键 17 是 AT_CLKTCK，表示每秒时钟 tick 数。
        hz=dict(struct.iter_unpack("<QQ",auxv))[17]
        fields=result[0].rsplit(")",1)[1].split()
        return dict(ticks=int(fields[11])+int(fields[12]),rss_kib=int(result[1].split()[1]),
                    threads=int(result[2].split()[1]),uptime=float(result[3].split()[0]),hz=hz)

    phases=[("idle",args.seconds)]
    if not args.idle_only: phases += [("pressure",args.seconds),("recovery",10)]
    if args.io_test: phases += [("io",args.seconds),("io_recovery",10)]
    if args.network_test: phases += [("fin",5),("rst",5),("network_recovery",5)]
    try:
        with socket.socket() as listener,(output/"metrics.jsonl").open("w") as raw:
            listener.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
            listener.bind(("0.0.0.0",args.port)); listener.listen(1); listener.settimeout(12)
            observer,pid=launch("./observer"+(" --no-block-tcp" if args.no_block_tcp else ""),
                                args.remote_dir+"/observer","observer")
            client,_=listener.accept(); client.setblocking(False)
            (output/"map_fdinfo.txt").write_bytes(subprocess.check_output(ssh+[
                "cat /proc/{}/fdinfo/*".format(pid)],timeout=8))
            for phase,seconds in phases:
                load=None
                extra_load=None
                if phase=="pressure":
                    load,_=launch("nice -n {} stress-ng --cpu {} --cpu-method loop --timeout {}s --metrics-brief".format(
                        args.cpu_nice,args.workers,seconds),"/usr/bin/stress-ng","stress")
                    if args.switch_workers:
                        extra_load,_=launch("nice -n {} stress-ng --switch {} --switch-freq 200 --timeout {}s --metrics-brief".format(
                            args.switch_nice,args.switch_workers,seconds),"/usr/bin/stress-ng","switch")
                    # 记录实际应用的nice值，而非只记录命令意图；只读自身负载进程。
                    load_stats={}
                    for _,load_pid,_,label in processes:
                        if label in ("stress","switch"):
                            stat=subprocess.check_output(ssh+["cat /proc/{}/stat".format(load_pid)],timeout=8).decode()
                            fields=stat.rsplit(")",1)[1].split()
                            load_stats[label]=dict(pid=load_pid,priority=int(fields[15]),nice=int(fields[16]),stat=stat)
                    (output/"load_processes.json").write_text(json.dumps(load_stats,ensure_ascii=False,indent=2))
                if phase in ("io","fin","rst"):
                    command="./validation_load {} {}{}".format(
                        phase,shlex.quote(test_file)+" " if phase=="io" else "",seconds)
                    load,_=launch(command,args.remote_dir+"/validation_load",phase+"_load")
                before=snapshot(pid)
                cpus=[]; io_wait=[]; latency=[]; blocks=[]; tcps=[]; decisions=[]; errors=[]
                started=time.monotonic()
                while time.monotonic()-started<seconds:
                    if observer.poll() is not None: raise RuntimeError("Observer提前退出")
                    if not select.select([client],[],[],0.25)[0]: continue
                    chunk=client.recv(65536)
                    if not chunk: raise RuntimeError("Observer断开连接")
                    pending+=chunk
                    while b"\n" in pending:
                        line,pending=pending.split(b"\n",1)
                        now=time.monotonic()
                        try: metric=parse_metric(line)
                        except MetricParseError as error:
                            errors.append(str(error))
                            raw.write(json.dumps(dict(phase=phase,parse_error=str(error),line=line.decode(errors="replace")),ensure_ascii=False)+"\n")
                            continue
                        engine.update(metric,now)
                        raw.write(json.dumps(dict(phase=phase,received_monotonic=now,metric=metric.data),ensure_ascii=False)+"\n")
                        if metric.type=="cpu" and metric.available:
                            cpus.append(metric.data["usage_percent"]); io_wait.append(metric.data.get("iowait_percent",0))
                        if metric.type=="scheduler_latency" and metric.available: latency.append(metric.data)
                        if metric.type=="block_io_stats" and metric.available: blocks.append(metric.data)
                        if metric.type=="tcp_retransmit_stats" and metric.data.get("cpu")==-1: tcps.append(metric.data)
                        anchor={"scheduler_latency":0,"block_io_stats":1,"tcp_retransmit_stats":2}.get(metric.type)
                        if anchor is not None and (anchor!=2 or metric.data.get("cpu")==-1):
                            decisions.append(asdict(engine.evaluate(now).rules[anchor]))
                after=snapshot(pid)
                valid_tcp=[item for item in tcps if item.get("rate_valid")]
                summary=dict(seconds=seconds,cpu_average=sum(cpus)/len(cpus) if cpus else None,
                    iowait_average=sum(io_wait)/len(io_wait) if io_wait else None,cpu_samples=len(cpus),
                    scheduler=distribution(latency),block=distribution(blocks),
                    tcp=dict(windows=len(tcps),valid_rate_windows=len(valid_tcp),
                        retransmit_rate_average=sum(item["retransmit_rate"] for item in valid_tcp)/len(valid_tcp) if valid_tcp else None,
                        retransmit_rate_max=max((item["retransmit_rate"] for item in valid_tcp),default=None),
                        reset_events=sum(item.get("reset_sent_count",0)+item.get("reset_received_count",0) for item in valid_tcp),
                        last=tcps[-1] if tcps else None),
                    agent_cpu_one_core_percent=(after["ticks"]-before["ticks"])/before["hz"]/(after["uptime"]-before["uptime"])*100,
                    agent_before=before,agent_after=after,parse_errors=errors,
                    rules={name:{state:sum(item["rule_name"]==name and item["status"]==state for item in decisions)
                                 for state in ("NORMAL","WARNING","UNKNOWN")}
                           for name in ("CPU竞争异常","存储延迟异常","网络质量异常")})
                summaries[phase]=summary
                (output/(phase+"_decisions.json")).write_text(json.dumps(decisions,ensure_ascii=False,indent=2))
                print(phase,json.dumps(summary,ensure_ascii=False),flush=True)
                if load:
                    load.wait(timeout=10)
                    if load.returncode!=0: raise RuntimeError("负载进程{}退出码{}".format(phase,load.returncode))
                if extra_load:
                    extra_load.wait(timeout=10)
                    if extra_load.returncode!=0: raise RuntimeError("切换负载进程退出失败")
    finally:
        if client: client.close()
        for process,pid,exe,label in reversed(processes):
            # 仅当远端 PID 的可执行文件仍匹配时发送指定信号。
            def stop(signal):
                subprocess.run(ssh+["test \"$(readlink /proc/{}/exe)\" != {} || kill -{} {}".format(
                    pid,shlex.quote(exe),signal,pid)],timeout=8,check=False)
            stop("INT")
            try: log=process.communicate(timeout=10)[0]
            except subprocess.TimeoutExpired:
                stop("KILL"); process.kill(); log=process.communicate()[0]
            (output/(label+".log")).write_bytes(log)
        (output/"summary.json").write_text(json.dumps(summaries,ensure_ascii=False,indent=2))
        # C负载自己用O_EXCL创建/删除文件；本脚本只检查，不盲目清理任何路径。
        exists=subprocess.run(ssh+["test -e "+shlex.quote(test_file)],timeout=8).returncode==0
        if exists: print("需人工检查本次专用文件："+test_file,file=sys.stderr)
    if not summaries or any(item["parse_errors"] or not item["scheduler"]["samples"] for item in summaries.values()):
        raise RuntimeError("解析失败或Scheduler空采样，检查原始证据")


if __name__=="__main__":
    main()
