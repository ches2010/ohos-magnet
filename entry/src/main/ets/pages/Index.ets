import common from '@ohos.app.ability.common';
import picker from '@ohos.file.picker';
import fs from '@ohos.file.fs';
import pasteboard from '@ohos.pasteboard';
import { LogExport, TaskManager, UiTask } from '../service/TaskManager';
import { FileListResult, TorrentFile, TorrentService } from '../service/TorrentService';

@Entry
@Component
struct Index {
  @State magnet: string = '';
  @State tasks: UiTask[] = [];
  @State files: TorrentFile[] = [];
  @State message: string = '';
  @State fileHash: string = '';
  @State fileTitle: string = '';
  @State fileHint: string = '';
  @State alerts: string[] = [];
  @State logText: string = '';
  @State logPath: string = '';
  @State showLog: boolean = false;
  private timerId: number = -1;
  private tick: number = 0;

  aboutToAppear(): void {
    const ctx = getContext(this) as common.UIAbilityContext;
    TaskManager.init(ctx).then(() => {
      this.message = TaskManager.getStatus();
      this.tasks = TaskManager.refresh();
    });
    this.timerId = setInterval(() => {
      this.tasks = TaskManager.refresh();
      this.alerts = TorrentService.recentAlerts();
      this.tick = this.tick + 1;
      if (this.fileHash !== '' && (this.tick % 2) === 0) {
        this.refreshFiles();
      }
    }, 500);
  }

  aboutToDisappear(): void {
    if (this.timerId >= 0) {
      clearInterval(this.timerId);
    }
    TaskManager.saveAll();
  }

  private onAdd(): void {
    const h: string = TaskManager.add(this.magnet);
    this.message = h === '' ? '解析失败或引擎未就绪' : ('已添加 ' + h);
    this.tasks = TaskManager.refresh();
  }

  private async onPickTorrent(): Promise<void> {
    try {
      const ctx = getContext(this) as common.UIAbilityContext;
      const opts = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      opts.fileSuffixFilters = ['.torrent'];
      const docPicker = new picker.DocumentViewPicker(ctx);
      const uris: string[] = await docPicker.select(opts);
      if (uris.length === 0) {
        return;
      }
      const file = fs.openSync(uris[0], fs.OpenMode.READ_ONLY);
      const stat = fs.statSync(file.fd);
      const buf = new ArrayBuffer(stat.size);
      fs.readSync(file.fd, buf);
      fs.closeSync(file);
      const ih: string = TaskManager.addTorrentFile(buf);
      this.message = ih === '' ? '种子文件解析失败' : ('已添加种子 ' + ih);
      this.tasks = TaskManager.refresh();
    } catch (e) {
      this.message = '选择或读取 .torrent 失败';
    }
  }

  private openFiles(t: UiTask): void {
    this.fileHash = t.infoHash;
    this.fileTitle = t.name === '' ? ('任务 ' + t.id) : t.name;
    this.files = [];
    this.refreshFiles();
  }

  private sameFiles(a: TorrentFile[], b: TorrentFile[]): boolean {
    if (a.length !== b.length) {
      return false;
    }
    for (let i = 0; i < a.length; i++) {
      if (a[i].index !== b[i].index || a[i].path !== b[i].path || a[i].size !== b[i].size) {
        return false;
      }
    }
    return true;
  }

  private refreshFiles(): void {
    if (this.fileHash === '') {
      return;
    }
    const t: UiTask | null = TaskManager.findTask(this.fileHash);
    if (t === null || t.id < 0) {
      this.files = [];
      this.fileHint = '任务句柄未就绪（id<0），无法读取文件列表';
      return;
    }
    const r: FileListResult = TorrentService.listFiles(t.id);
    if (r.ok && r.files.length > 0) {
      if (!this.sameFiles(this.files, r.files)) {
        this.files = r.files;
      }
      this.fileHint = '共 ' + r.files.length + ' 个文件';
    } else if (!r.hasMeta) {
      if (this.files.length !== 0) {
        this.files = [];
      }
      this.fileHint = '元数据尚未获取：peers=' + t.peers + ' trkOk=' + t.trackerReplies
        + ' trkErr=' + t.trackerErrors + '。拿到元数据后会自动列出文件';
    } else {
      if (this.files.length !== 0) {
        this.files = [];
      }
      this.fileHint = '元数据已获取但没有可列出的文件：' + r.error;
    }
  }

  private isSelected(idx: number): boolean {
    const t: UiTask | null = TaskManager.findTask(this.fileHash);
    if (t === null) {
      return false;
    }
    return t.selected.indexOf(idx) >= 0;
  }

  private toggleFile(idx: number): void {
    TaskManager.toggleSelect(this.fileHash, idx);
    this.tasks = TaskManager.refresh();
  }

  private onExportLog(): void {
    const r: LogExport = TaskManager.exportLog();
    this.logText = r.text;
    this.logPath = r.path;
    this.showLog = true;
    this.message = r.text === '' ? '导出日志失败' : ('日志已导出：' + r.path);
    this.copyToClipboard(r.text);
  }

  private copyToClipboard(text: string): void {
    if (text === '') {
      return;
    }
    try {
      const data = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, text);
      pasteboard.getSystemPasteboard().setData(data).then(() => {
        this.message = '日志已复制到剪贴板；文件：' + this.logPath;
      }).catch(() => {
        this.message = '日志已写入文件：' + this.logPath;
      });
    } catch (e) {
      this.message = '日志已写入文件：' + this.logPath;
    }
  }

  build() {
    Column({ space: 8 }) {
      Text('ohos-magnet · v0.3.0').fontSize(20).fontWeight(FontWeight.Bold)
      Text(this.message).fontSize(12).fontColor(Color.Gray).width('100%')

      TextInput({ placeholder: 'magnet:?xt=urn:btih:...', text: this.magnet })
        .onChange((v: string) => {
          this.magnet = v;
        })
        .width('100%')

      Row({ space: 8 }) {
        Button('添加磁力').onClick(() => {
          this.onAdd();
        })
        Button('添加种子文件').onClick(() => {
          this.onPickTorrent();
        })
        Button('保存全部').onClick(() => {
          TaskManager.saveAll();
          this.message = '已触发保存（fastresume + .torrent + 数据库）';
        })
      }

      Row({ space: 8 }) {
        Button('网络检测').onClick(() => {
          this.message = 'net: ' + TorrentService.netCheck();
        })
        Button('导出日志').onClick(() => {
          this.onExportLog();
        })
        Button('清空选择').onClick(() => {
          this.fileHash = '';
          this.files = [];
        })
      }

      List({ space: 8 }) {
        ForEach(this.tasks, (t: UiTask) => {
          ListItem() {
            Column({ space: 4 }) {
              Text((t.name === '' ? ('任务 ' + t.id) : t.name) + (t.state === 'paused' ? '  [已暂停]' : '')).fontSize(14)
              Text(t.state + '  ' + t.doneBytes + '/' + t.totalBytes + '  peers=' + t.peers + '  meta=' + t.hasMeta + '  saved=' + t.resumeSaved).fontSize(11)
              Text('trk=' + t.trackers + '  dhtAnn=' + t.announcingDht + '  trkAnn=' + t.announcingTrackers + '  trkOk=' + t.trackerReplies + '  trkErr=' + t.trackerErrors).fontSize(10).fontColor(Color.Gray)
              if (t.lastError !== '') {
                Text('err: ' + t.lastError).fontSize(10).fontColor(Color.Red)
              }
              Row({ space: 8 }) {
                Button('查看文件').onClick(() => {
                  this.openFiles(t);
                })
                Button(t.state === 'paused' ? '继续' : '暂停').onClick(() => {
                  if (t.state === 'paused') {
                    TaskManager.resumeTask(t.infoHash);
                  } else {
                    TaskManager.pauseTask(t.infoHash);
                  }
                  this.tasks = TaskManager.refresh();
                })
                Button('删除').onClick(() => {
                  TaskManager.removeTask(t.infoHash);
                  if (this.fileHash === t.infoHash) {
                    this.fileHash = '';
                    this.files = [];
                  }
                  this.tasks = TaskManager.refresh();
                })
              }
            }.alignItems(HorizontalAlign.Start)
          }
        }, (t: UiTask) => t.infoHash)
      }.layoutWeight(1).width('100%')

      if (this.fileHash !== '') {
        Column({ space: 4 }) {
          Row({ space: 8 }) {
            Text('文件列表 · ' + this.fileTitle).fontSize(13).fontWeight(FontWeight.Bold).layoutWeight(1)
            Button('全部').onClick(() => {
              TaskManager.clearSelection(this.fileHash);
              this.tasks = TaskManager.refresh();
            })
            Button('关闭').onClick(() => {
              this.fileHash = '';
              this.files = [];
            })
          }.width('100%')

          Text(this.fileHint).fontSize(11).fontColor(Color.Gray).width('100%')

          List({ space: 4 }) {
            ForEach(this.files, (f: TorrentFile) => {
              ListItem() {
                Row({ space: 6 }) {
                  Text(this.isSelected(f.index) ? '☑' : '☐').fontSize(16).onClick(() => {
                    this.toggleFile(f.index);
                  })
                  Text(f.index + '  ' + f.size + ' B  ' + f.path).fontSize(11)
                }
              }
            }, (f: TorrentFile) => this.fileHash + '#' + f.index + '#' + f.path)
          }.height(160).width('100%')
        }.width('100%')
      }

      if (this.showLog) {
        Column({ space: 4 }) {
          Row({ space: 8 }) {
            Text('日志（' + this.logText.length + ' 字符）').fontSize(13).fontWeight(FontWeight.Bold).layoutWeight(1)
            Button('复制').onClick(() => {
              this.copyToClipboard(this.logText);
            })
            Button('关闭').onClick(() => {
              this.showLog = false;
            })
          }.width('100%')

          Text(this.logPath).fontSize(10).fontColor(Color.Gray).width('100%')

          Scroll() {
            Text(this.logText).fontSize(9).fontColor(Color.Black).width('100%')
          }.height(180).width('100%').backgroundColor('#F2F2F2')
        }.width('100%')
      }

      if (this.alerts.length > 0) {
        Text('最近告警（旧→新，最近 ' + this.alerts.length + ' 条）').fontSize(12).fontWeight(FontWeight.Bold)
        List({ space: 2 }) {
          ForEach(this.alerts, (a: string, idx: number) => {
            ListItem() {
              Text(a).fontSize(10).fontColor(Color.Gray)
            }
          }, (a: string, idx: number) => idx.toString() + '#' + a)
        }.height(90).width('100%')
      }
    }
    .padding(16)
    .width('100%')
    .height('100%')
  }
}
