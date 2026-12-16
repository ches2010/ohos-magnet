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
  error: string;
}

export interface TorrentFile {
  index: number;
  path: string;
  size: number;
}

export class TorrentService {
  private static inited: boolean = false;

  static init(saveDir: string): boolean {
    if (TorrentService.inited) {
      return true;
    }
    const ok: boolean = napi.init(saveDir) as boolean;
    TorrentService.inited = ok;
    return ok;
  }

  static addMagnet(uri: string): number {
    const info: MagnetInfo = parseMagnet(uri);
    const id: number = napi.addMagnet(uri) as number;
    return id;
  }

  static poll(): TaskStatus[] {
    try {
      const raw: string = napi.poll() as string;
      return JSON.parse(raw) as TaskStatus[];
    } catch (e) {
      return [];
    }
  }

  static listFiles(taskId: number): TorrentFile[] {
    try {
      const raw: string = napi.listFiles(taskId) as string;
      return JSON.parse(raw) as TorrentFile[];
    } catch (e) {
      return [];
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
