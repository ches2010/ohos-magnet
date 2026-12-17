import relationalStore from '@ohos.data.relationalStore';
import common from '@ohos.app.ability.common';

export interface TaskRow {
  infoHash: string;
  magnetUri: string;
  name: string;
  status: string;
  totalBytes: number;
  doneBytes: number;
  selectedFiles: string;
  updatedAt: number;
}

const CREATE_SQL: string = 'CREATE TABLE IF NOT EXISTS task (' +
  'info_hash TEXT PRIMARY KEY, magnet_uri TEXT, name TEXT, status TEXT, ' +
  'total_bytes INTEGER, done_bytes INTEGER, selected_files TEXT, updated_at INTEGER)';

const UPSERT_SQL: string = 'INSERT OR REPLACE INTO task ' +
  '(info_hash, magnet_uri, name, status, total_bytes, done_bytes, selected_files, updated_at) ' +
  'VALUES (?,?,?,?,?,?,?,?)';

export class TaskStore {
  private store: relationalStore.RdbStore | null = null;
  private ready: boolean = false;

  async init(context: common.UIAbilityContext): Promise<boolean> {
    try {
      const cfg: relationalStore.StoreConfig = {
        name: 'ohos_magnet_v2.db',
        securityLevel: relationalStore.SecurityLevel.S1
      };
      this.store = await relationalStore.getRdbStore(context, cfg);
      await this.store.executeSql(CREATE_SQL);
      this.ready = true;
      return true;
    } catch (e) {
      this.ready = false;
      return false;
    }
  }

  async upsert(row: TaskRow): Promise<void> {
    if (!this.ready || this.store === null) {
      return;
    }
    try {
      const args: Array<relationalStore.ValueType> = [
        row.infoHash, row.magnetUri, row.name, row.status,
        row.totalBytes, row.doneBytes, row.selectedFiles, row.updatedAt
      ];
      await this.store.executeSql(UPSERT_SQL, args);
    } catch (e) {
      // ignore
    }
  }

  async remove(infoHash: string): Promise<void> {
    if (!this.ready || this.store === null) {
      return;
    }
    try {
      await this.store.executeSql('DELETE FROM task WHERE info_hash = ?', [infoHash]);
    } catch (e) {
      // ignore
    }
  }

  async list(): Promise<TaskRow[]> {
    const out: TaskRow[] = [];
    if (!this.ready || this.store === null) {
      return out;
    }
    try {
      const rs: relationalStore.ResultSet = await this.store.querySql(
        'SELECT info_hash, magnet_uri, name, status, total_bytes, done_bytes, selected_files, updated_at FROM task ORDER BY updated_at DESC');
      while (rs.goToNextRow()) {
        out.push({
          infoHash: rs.getString(rs.getColumnIndex('info_hash')),
          magnetUri: rs.getString(rs.getColumnIndex('magnet_uri')),
          name: rs.getString(rs.getColumnIndex('name')),
          status: rs.getString(rs.getColumnIndex('status')),
          totalBytes: rs.getLong(rs.getColumnIndex('total_bytes')),
          doneBytes: rs.getLong(rs.getColumnIndex('done_bytes')),
          selectedFiles: rs.getString(rs.getColumnIndex('selected_files')),
          updatedAt: rs.getLong(rs.getColumnIndex('updated_at'))
        });
      }
      rs.close();
    } catch (e) {
      // ignore
    }
    return out;
  }
}
