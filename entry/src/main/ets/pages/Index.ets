import { TorrentService, TaskStatus, TorrentFile } from '../service/TorrentService';

@Entry
@Component
struct Index {
  @State magnet: string = '';
  @State tasks: TaskStatus[] = [];
  @State files: TorrentFile[] = [];
  @State message: string = '';
  @State fileTaskId: number = -1;
  private timerId: number = -1;

  aboutToAppear(): void {
    const ctx = getContext(this);
    const ok: boolean = TorrentService.init(ctx.filesDir + '/torrents');
    this.message = ok ? ('引擎 libtorrent ' + TorrentService.version() + ' 就绪') : '原生引擎初始化失败';
    this.timerId = setInterval(() => {
      this.tasks = TorrentService.poll();
    }, 500);
  }

  aboutToDisappear(): void {
    if (this.timerId >= 0) {
      clearInterval(this.timerId);
    }
    TorrentService.shutdown();
  }

  private onAdd(): void {
    try {
      const id: number = TorrentService.addMagnet(this.magnet);
      this.message = id >= 0 ? ('已添加 taskId=' + id) : '添加失败（引擎未就绪或磁力不合法）';
    } catch (e) {
      this.message = '解析失败: ' + (e as Error).message;
    }
  }

  build() {
    Column({ space: 12 }) {
      Text('ohos-magnet · M1').fontSize(20).fontWeight(FontWeight.Bold)
      Text(this.message).fontSize(12).fontColor(Color.Gray).width('100%')

      TextInput({ placeholder: 'magnet:?xt=urn:btih:...', text: this.magnet })
        .onChange((v: string) => {
          this.magnet = v;
        })
        .width('100%')

      Button('添加磁力').onClick(() => {
        this.onAdd();
      })

      List({ space: 8 }) {
        ForEach(this.tasks, (t: TaskStatus) => {
          ListItem() {
            Column({ space: 4 }) {
              Text(t.name === '' ? ('任务 ' + t.id) : t.name).fontSize(14)
              Text(t.state + '  ' + t.doneBytes + '/' + t.totalBytes + '  peers=' + t.peers).fontSize(11)
              Button('查看文件').onClick(() => {
                this.fileTaskId = t.id;
                this.files = TorrentService.listFiles(t.id);
              })
            }.alignItems(HorizontalAlign.Start)
          }
        }, (t: TaskStatus) => t.id.toString())
      }.layoutWeight(1).width('100%')

      if (this.fileTaskId >= 0) {
        Text('文件列表（task ' + this.fileTaskId + '）').fontSize(14).fontWeight(FontWeight.Bold)
        List({ space: 4 }) {
          ForEach(this.files, (f: TorrentFile) => {
            ListItem() {
              Text(f.index + '  ' + f.size + ' B  ' + f.path).fontSize(11)
            }
          }, (f: TorrentFile) => f.index.toString())
        }.layoutWeight(1).width('100%')
      }
    }
    .padding(16)
    .width('100%')
    .height('100%')
  }
}
