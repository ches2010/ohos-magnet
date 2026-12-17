import common from '@ohos.app.ability.common';
import { TaskRow, TaskStore } from './TaskStore';
import { AddTorrentResult, TaskStatus, TorrentService } from './TorrentService';
import { MagnetInfo, parseMagnet } from '../model/Magnet';

export interface LogExport {
  path: string;
  text: string;
}

export interface UiTask {
  id: number;          // native task id；-1 = 未恢复成功
  infoHash: string;
  magnetUri: string;
  name: string;
  state: string;       // fetching_metadata / downloading / queued / paused / completed / error
  totalBytes: number;
  doneBytes: number;
  peers: number;
  hasMeta: boolean;
  resumeSaved: boolean;
  announcingDht: boolean;
  announcingTrackers: boolean;
  trackerReplies: number;
  trackerErrors: number;
  lastError: string;
  trackers: number;
  selected: number[];  // 选中文件下标；空 = 全部
  selectedApplied: boolean;
}

export class TaskManager {
  private static store: TaskStore = new TaskStore();
  private static tasks: UiTask[] = [];
  private static active: boolean = false;
  private static ready: boolean = false;
  private static status: string = '';

  static async init(ctx: common.UIAbilityContext): Promise<boolean> {
    const ok: boolean = TorrentService.init(ctx.filesDir + '/torrents');
    if (!ok) {
      TaskManager.status = '原生引擎初始化失败';
      return false;
    }
    await TaskManager.store.init(ctx);
    TaskManager.active = true;
    await TaskManager.restoreAll();
    TaskManager.ready = true;
    TaskManager.status = '引擎 libtorrent ' + TorrentService.version() + ' 就绪';
    return true;
  }

  static getStatus(): string {
    return TaskManager.status;
  }

  static isReady(): boolean {
    return TaskManager.ready;
  }

  private static clone(t: UiTask): UiTask {
    const c: UiTask = {
      id: t.id,
      infoHash: t.infoHash,
      magnetUri: t.magnetUri,
      name: t.name,
      state: t.state,
      totalBytes: t.totalBytes,
      doneBytes: t.doneBytes,
      peers: t.peers,
      hasMeta: t.hasMeta,
      resumeSaved: t.resumeSaved,
      announcingDht: t.announcingDht,
      announcingTrackers: t.announcingTrackers,
      trackerReplies: t.trackerReplies,
      trackerErrors: t.trackerErrors,
      lastError: t.lastError,
      trackers: t.trackers,
      selected: t.selected.slice(),
      selectedApplied: t.selectedApplied
    };
    return c;
  }

  static findTask(infoHash: string): UiTask | null {
    for (let i = 0; i < TaskManager.tasks.length; i++) {
      if (TaskManager.tasks[i].infoHash === infoHash) {
        return TaskManager.tasks[i];
      }
    }
    return null;
  }

  private static findById(id: number): UiTask | null {
    for (let i = 0; i < TaskManager.tasks.length; i++) {
      if (TaskManager.tasks[i].id === id) {
        return TaskManager.tasks[i];
      }
    }
    return null;
  }

  private static persist(t: UiTask): void {
    const row: TaskRow = {
      infoHash: t.infoHash,
      magnetUri: t.magnetUri,
      name: t.name,
      status: t.state,
      totalBytes: t.totalBytes,
      doneBytes: t.doneBytes,
      selectedFiles: JSON.stringify(t.selected),
      updatedAt: Date.now()
    };
    TaskManager.store.upsert(row);
  }

  // 启动恢复：fastresume 优先，其次 magnet；已暂停任务保持暂停
  private static async restoreAll(): Promise<void> {
    const rows: TaskRow[] = await TaskManager.store.list();
    for (let i = 0; i < rows.length; i++) {
      const row: TaskRow = rows[i];
      let id: number = -1;
      if (row.infoHash !== '') {
        id = TorrentService.restoreTask(TorrentService.resumePathFor(row.infoHash));
      }
      if (id < 0 && row.magnetUri !== '') {
        try {
          id = TorrentService.addMagnet(row.magnetUri);
        } catch (e) {
          id = -1;
        }
      }
      let selected: number[] = [];
      if (row.selectedFiles !== '') {
        try {
          selected = JSON.parse(row.selectedFiles) as number[];
        } catch (e) {
          selected = [];
        }
      }
      const t: UiTask = {
        id: id,
        infoHash: row.infoHash,
        magnetUri: row.magnetUri,
        name: row.name,
        state: row.status === '' ? 'queued' : row.status,
        totalBytes: row.totalBytes,
        doneBytes: row.doneBytes,
        peers: 0,
        hasMeta: false,
        resumeSaved: true,
        announcingDht: false,
        announcingTrackers: false,
        trackerReplies: 0,
        trackerErrors: 0,
        lastError: '',
        trackers: 0,
        selected: selected,
        selectedApplied: false
      };
      TaskManager.tasks.push(t);
      if (id >= 0) {
        if (selected.length > 0) {
          TaskManager.applySelection(row.infoHash);
        }
        if (row.status === 'paused') {
          TorrentService.pause(id);
          t.state = 'paused';
        }
      }
    }
  }

  // 添加磁力：返回 infoHash；'' = 失败
  static add(uri: string): string {
    let info: MagnetInfo;
    try {
      info = parseMagnet(uri);
    } catch (e) {
      return '';
    }
    if (TaskManager.findTask(info.infoHash) !== null) {
      return info.infoHash;
    }
    const id: number = TorrentService.addMagnet(uri);
    if (id < 0) {
      return '';
    }
    const t: UiTask = {
      id: id,
      infoHash: info.infoHash,
      magnetUri: uri,
      name: info.name,
      state: 'fetching_metadata',
      totalBytes: 0,
      doneBytes: 0,
      peers: 0,
      hasMeta: false,
      resumeSaved: false,
      announcingDht: false,
      announcingTrackers: false,
      trackerReplies: 0,
      trackerErrors: 0,
      lastError: '',
      trackers: 0,
      selected: [],
      selectedApplied: true
    };
    TaskManager.tasks.push(t);
    TaskManager.persist(t);
    return info.infoHash;
  }

  // 每 500ms 调：合并 native 状态，并返回 UI 用副本数组
  static refresh(): UiTask[] {
    if (!TaskManager.active) {
      return [];
    }
    const list: TaskStatus[] = TorrentService.poll();
    for (let i = 0; i < list.length; i++) {
      const s: TaskStatus = list[i];
      const t: UiTask | null = TaskManager.findById(s.id);
      if (t === null) {
        continue;
      }
      t.state = s.state;
      if (s.name !== '') {
        t.name = s.name;
      }
      t.totalBytes = s.totalBytes;
      t.doneBytes = s.doneBytes;
      t.peers = s.peers;
      t.hasMeta = s.hasMeta;
      t.resumeSaved = s.resumeSaved;
      t.announcingDht = s.announcingDht;
      t.announcingTrackers = s.announcingTrackers;
      t.trackerReplies = s.trackerReplies;
      t.trackerErrors = s.trackerErrors;
      t.lastError = s.lastError;
      t.trackers = s.trackers;
      if (!t.selectedApplied && s.hasMeta && t.selected.length > 0) {
        TaskManager.applySelection(t.infoHash);
      }
    }
    const out: UiTask[] = [];
    for (let i = 0; i < TaskManager.tasks.length; i++) {
      out.push(TaskManager.clone(TaskManager.tasks[i]));
    }
    return out;
  }

  // 从 .torrent 文件内容添加任务（元数据立即可用，文件列表无需等网络）；返回 infoHash，'' = 失败
  static addTorrentFile(buf: ArrayBuffer): string {
    const r: AddTorrentResult = TorrentService.addTorrentBuffer(buf);
    if (!r.ok || r.id < 0 || r.infoHash === '') {
      return '';
    }
    if (TaskManager.findTask(r.infoHash) !== null) {
      return r.infoHash;
    }
    const t: UiTask = {
      id: r.id,
      infoHash: r.infoHash,
      magnetUri: '',
      name: r.name,
      state: 'queued',
      totalBytes: 0,
      doneBytes: 0,
      peers: 0,
      hasMeta: true,
      resumeSaved: false,
      announcingDht: false,
      announcingTrackers: false,
      trackerReplies: 0,
      trackerErrors: 0,
      lastError: '',
      trackers: 0,
      selected: [],
      selectedApplied: true
    };
    TaskManager.tasks.push(t);
    TaskManager.persist(t);
    return r.infoHash;
  }

  // 汇总诊断日志：写入 filesDir/torrents/logs/ohos-magnet-<ts>.log 并返回内容
  static exportLog(): LogExport {
    const path: string = TorrentService.getSaveDir() + '/logs/ohos-magnet-' + Date.now() + '.log';
    const text: string = TorrentService.exportLog(path);
    const r: LogExport = { path: path, text: text };
    return r;
  }

  static toggleSelect(infoHash: string, idx: number): void {
    const t: UiTask | null = TaskManager.findTask(infoHash);
    if (t === null) {
      return;
    }
    const pos: number = t.selected.indexOf(idx);
    if (pos >= 0) {
      t.selected.splice(pos, 1);
    } else {
      t.selected.push(idx);
    }
    t.selectedApplied = false;
    if (t.hasMeta) {
      TaskManager.applySelection(infoHash);
    }
    TaskManager.persist(t);
  }

  static clearSelection(infoHash: string): void {
    const t: UiTask | null = TaskManager.findTask(infoHash);
    if (t === null) {
      return;
    }
    t.selected = [];
    t.selectedApplied = true;
    if (t.id >= 0) {
      TorrentService.setFilePriority(t.id, [], 1);
    }
    TaskManager.persist(t);
  }

  static applySelection(infoHash: string): boolean {
    const t: UiTask | null = TaskManager.findTask(infoHash);
    if (t === null || t.id < 0 || !t.hasMeta) {
      return false;
    }
    const ok: boolean = TorrentService.setFilePriority(t.id, t.selected, 1);
    if (ok) {
      t.selectedApplied = true;
    }
    return ok;
  }

  static pauseTask(infoHash: string): void {
    const t: UiTask | null = TaskManager.findTask(infoHash);
    if (t === null || t.id < 0) {
      return;
    }
    TorrentService.pause(t.id);
    t.state = 'paused';
    TaskManager.persist(t);
  }

  static resumeTask(infoHash: string): void {
    const t: UiTask | null = TaskManager.findTask(infoHash);
    if (t === null || t.id < 0) {
      return;
    }
    TorrentService.resume(t.id);
    t.state = 'downloading';
    TaskManager.persist(t);
  }

  static removeTask(infoHash: string): void {
    const t: UiTask | null = TaskManager.findTask(infoHash);
    if (t !== null && t.id >= 0) {
      TorrentService.remove(t.id, false);
    }
    const next: UiTask[] = [];
    for (let i = 0; i < TaskManager.tasks.length; i++) {
      if (TaskManager.tasks[i].infoHash !== infoHash) {
        next.push(TaskManager.tasks[i]);
      }
    }
    TaskManager.tasks = next;
    TaskManager.store.remove(infoHash);
  }

  // 保存全部任务：fastresume + .torrent + RDB
  static saveAll(): void {
    if (!TaskManager.ready) {
      return;
    }
    for (let i = 0; i < TaskManager.tasks.length; i++) {
      const t: UiTask = TaskManager.tasks[i];
      if (t.id >= 0) {
        TorrentService.saveState(t.id,
          TorrentService.resumePathFor(t.infoHash),
          TorrentService.torrentPathFor(t.infoHash));
      }
      TaskManager.persist(t);
    }
    // 留一轮轮询时间让 save_resume_data_alert 落盘
    setTimeout(() => {
      if (TaskManager.active) {
        TorrentService.poll();
      }
    }, 800);
  }
}
