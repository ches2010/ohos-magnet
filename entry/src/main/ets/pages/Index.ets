import common from '@ohos.app.ability.common';
import { TaskManager, UiTask } from '../service/TaskManager';
import { TorrentFile, TorrentService } from '../service/TorrentService';

@Entry
@Component
struct Index {
  @State magnet: string = '';
  @State tasks: UiTask[] = [];
  @State files: TorrentFile[] = [];
  @State message: string = '';
  @State fileHash: string = '';
  @State alerts: string[] = [];
  private timerId: number = -1;

  aboutToAppear(): void {
    const ctx = getContext(this) as common.UIAbilityContext;
    TaskManager.init(ctx).then(() => {
      this.message = TaskManager.getStatus();
      this.tasks = TaskManager.refresh();
    });
    this.timerId = setInterval(() => {
      this.tasks = TaskManager.refresh();
      this.alerts = TorrentService.recentAlerts();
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

  private openFiles(t: UiTask): void {
    this.fileHash = t.infoHash;
    this.files = t.id >= 0 ? TorrentService.listFiles(t.id) : [];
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

  build() {
    Column({ space: 10 }) {
      Text('ohos-magnet · M2').fontSize(20).fontWeight(FontWeight.Bold)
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
        Button('保存全部').onClick(() => {
          TaskManager.saveAll();
          this.message = '已触发保存（progress 写入 resume/*.fastresume）';
        })
        Button('网络检测').onClick(() => {
          this.message = 'net: ' + TorrentService.netCheck();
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
                  this.tasks = TaskManager.refresh();
                })
              }
            }.alignItems(HorizontalAlign.Start)
          }
        }, (t: UiTask) => t.infoHash)
      }.layoutWeight(1).width('100%')

      if (this.fileHash !== '') {
        Row({ space: 8 }) {
          Text('文件列表（点 ☐ 选择要下载的文件）').fontSize(13)
          Button('全部').onClick(() => {
            TaskManager.clearSelection(this.fileHash);
            this.tasks = TaskManager.refresh();
          })
        }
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
          }, (f: TorrentFile) => f.index.toString())
        }.layoutWeight(1).width('100%')
      }

      if (this.alerts.length > 0) {
        Text('最近告警（旧→新，最近 ' + this.alerts.length + ' 条）').fontSize(12).fontWeight(FontWeight.Bold)
        List({ space: 2 }) {
          ForEach(this.alerts, (a: string) => {
            ListItem() {
              Text(a).fontSize(10).fontColor(Color.Gray)
            }
          })
        }.height(120).width('100%')
      }
    }
    .padding(16)
    .width('100%')
    .height('100%')
  }
}
