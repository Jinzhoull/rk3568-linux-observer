# 把已有 JSONL 输入诊断流程，可用于离线复查规则结果及标注为回放的展示。
"""用当前解析器/规则重放真实采集JSONL，输出独立证据，不修改原始采样。

截图可选；截图明确标为录制数据回放，不冒充实时Dashboard或实机正向告警。
"""
import argparse
from collections import Counter,defaultdict
from dataclasses import asdict
import json
import os
import pathlib
import sys
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]))
from dashboard.diagnosis_engine import DiagnosisEngine
from dashboard.metric_parser import parse_metric


# 按原始接收顺序回放 JSONL，输出诊断状态统计，并按参数保存 GUI 截图。
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input',type=pathlib.Path)
    parser.add_argument('--output',type=pathlib.Path,required=True)
    parser.add_argument('--screenshot',action='store_true')
    parser.add_argument('--cpu-alert-screenshots',action='store_true',
                        help='用真实记录回放首个CPU WARNING及恢复；截图明确非实时')
    args=parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=False)
    engine=DiagnosisEngine()
    decisions=[]; counts=defaultdict(Counter); io_records=[]; all_records=[]
    for line in args.input.read_text().splitlines():
        record=json.loads(line)
        if 'parse_error' in record: raise RuntimeError('原始记录含解析错误')
        value=parse_metric(json.dumps(record['metric']))
        all_records.append(value)
        engine.update(value,record['received_monotonic'])
        index={'scheduler_latency':0,'block_io_stats':1,'tcp_retransmit_stats':2}.get(value.type)
        if index is not None and (index!=2 or value.data.get('cpu')==-1):
            rule=engine.evaluate(record['received_monotonic']).rules[index]
            counts[record['phase']+' / '+rule.rule_name][rule.status]+=1
            decisions.append(dict(phase=record['phase'],rule=asdict(rule)))
        if record['phase']=='io': io_records.append(value)
    (args.output/'decisions.json').write_text(json.dumps(decisions,ensure_ascii=False,indent=2))
    (args.output/'summary.json').write_text(json.dumps(counts,ensure_ascii=False,indent=2))
    print(json.dumps(counts,ensure_ascii=False,indent=2))
    if args.screenshot or args.cpu_alert_screenshots:
        os.environ.setdefault('QT_QPA_PLATFORM','offscreen')
        from PyQt5.QtWidgets import QApplication
        from dashboard.dashboard import Dashboard
        app=QApplication([]); window=Dashboard('127.0.0.1',0)
        try:
            # 回放不需要接收线程；先排空启动/退出通知，避免其清掉已注入的回放值。
            window.server.stop()
            if not window.server.wait(1500): raise RuntimeError('回放接收线程未退出')
            app.processEvents()
            window.resize(1400,1400)
            window.refresh_timer.stop()  # 回放只随原始批次推进，避免额外刷新消费瞬时恢复说明。
            displayed=[None]
            original_render=window.diagnosis_widget.update_result
            # 留存界面刚使用的规则结果，供截图对应的证据文件复用。
            def capture_render(result):
                displayed[0]=result
                original_render(result)
            window.diagnosis_widget.update_result=capture_render
            window.setWindowTitle('RK3568 真实采样回放（非实时）')
            window.connection_label.setText('真实板端原始数据回放（非实时）；告警实测证据请查原始JSONL与决策文件')
            # 按源窗口分批，保持历史预热；PC新鲜度从回放接纳时刻起算。
            batch=[]; saw_warning=False; saw_recovery=False
            for value in all_records if args.cpu_alert_screenshots else io_records:
                batch.append(value)
                if value.type=='block_io_stats':
                    window.on_metrics(batch); batch=[]
                    rule=displayed[0].rules[0]
                    if args.cpu_alert_screenshots and ((not saw_warning and rule.status=='WARNING') or
                            (saw_warning and not saw_recovery and rule.status=='NORMAL')):
                        name='cpu_warning_replay' if not saw_warning else 'cpu_recovery_replay'
                        window.show(); app.processEvents()
                        if not window.grab().save(str(args.output/(name+'.png'))):
                            raise RuntimeError('截图保存失败')
                        (args.output/(name+'.json')).write_text(json.dumps(asdict(rule),ensure_ascii=False,indent=2))
                        if not saw_warning: saw_warning=True
                        else: saw_recovery=True
            if args.cpu_alert_screenshots and not(saw_warning and saw_recovery):
                raise RuntimeError('真实记录中没有可显示的CPU WARNING/恢复，不能生成伪告警截图')
            if args.screenshot:
                window.show(); app.processEvents()
                if not window.grab().save(str(args.output/'dashboard_io_replay.png')):
                    raise RuntimeError('截图保存失败')
        finally:
            window.close(); app.processEvents()


if __name__=='__main__': main()
