import napi from 'libtorrent_napi.so';
import { MagnetInfo, parseMagnet } from '../model/Magnet';

export interface TaskStatus {
  id: number;
  name: string;
  state: string;
  hasMeta: boolean;
  totalBytes: number;
  doneBytes: number;
  downRate: number;
  upRate: number;
  peers: number;
  seeds: number;
  progress: number;
  resumeSaved: boolean;
  announcingDht: boolean;
  announcingTrackers: boolean;
  trackerReplies: number;
  trackerErrors: number;
  lastError: string;
  trackers: number;
  error: string;
}

export interface TorrentFile {
  index: number;
  path: string;
  size: number;
}

export interface FileListResult {
  ok: boolean;
  hasMeta: boolean;
  count: number;
  files: TorrentFile[];
  error: string;
}

export interface AddTorrentResult {
  ok: boolean;
  id: number;
  infoHash: string;
  name: string;
  error: string;
}

export class TorrentService {
  private static inited: boolean = false;
  private static saveDir: string = '';

  static init(saveDir: string): boolean {
    if (TorrentService.inited) {
      return true;
    }
    const ok: boolean = napi.init(saveDir) as boolean;
    TorrentService.inited = ok;
    if (ok) {
      TorrentService.saveDir = saveDir;
    }
    return ok;
  }

  static getSaveDir(): string {
    return TorrentService.saveDir;
  }

  static resumePathFor(infoHash: string): string {
    return TorrentService.saveDir + '/resume/' + infoHash + '.fastresume';
  }

  static torrentPathFor(infoHash: string): string {
    return TorrentService.saveDir + '/meta/' + infoHash + '.torrent';
  }

  static addMagnet(uri: string): number {
    const info: MagnetInfo = parseMagnet(uri);
    const id: number = napi.addMagnet(uri) as number;
    return id;
  }

  static restoreTask(resumePath: string): number {
    return napi.restoreTask(resumePath) as number;
  }

  static setFilePriority(taskId: number, idxs: number[], prio: number): boolean {
    try {
      return napi.setFilePriority(taskId, idxs, prio) as boolean;
    } catch (e) {
      return false;
    }
  }

  static saveState(taskId: number, resumePath: string, torrentPath: string): boolean {
    try {
      return napi.saveState(taskId, resumePath, torrentPath) as boolean;
    } catch (e) {
      return false;
    }
  }

  static poll(): TaskStatus[] {
    try {
      const raw: string = napi.poll() as string;
      return JSON.parse(raw) as TaskStatus[];
    } catch (e) {
      return [];
    }
  }

  static recentAlerts(): string[] {
    try {
      const raw: string = napi.recentAlerts() as string;
      return JSON.parse(raw) as string[];
    } catch (e) {
      return [];
    }
  }

  static netCheck(): string {
    try {
      return napi.netCheck() as string;
    } catch (e) {
      return 'fail: exception';
    }
  }

  static listFiles(taskId: number): FileListResult {
    try {
      const raw: string = napi.listFiles(taskId) as string;
      return JSON.parse(raw) as FileListResult;
    } catch (e) {
      const fail: FileListResult = { ok: false, hasMeta: false, count: 0, files: [], error: 'parse fail' };
      return fail;
    }
  }

  static exportLog(path: string): string {
    try {
      return napi.exportLog(path) as string;
    } catch (e) {
      return '';
    }
  }

  static addTorrentBuffer(buf: ArrayBuffer): AddTorrentResult {
    try {
      const raw: string = napi.addTorrentBuffer(buf) as string;
      return JSON.parse(raw) as AddTorrentResult;
    } catch (e) {
      const fail: AddTorrentResult = { ok: false, id: -1, infoHash: '', name: '', error: 'parse fail' };
      return fail;
    }
  }

  static pause(taskId: number): void {
    napi.pause(taskId);
  }

  static resume(taskId: number): void {
    napi.resume(taskId);
  }

  static remove(taskId: number, deleteFiles: boolean): void {
    napi.remove(taskId, deleteFiles);
  }

  static shutdown(): void {
    napi.shutdown();
  }

  static version(): string {
    return napi.version() as string;
  }
}
