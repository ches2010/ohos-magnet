import UIAbility from '@ohos.app.ability.UIAbility';
import window from '@ohos.window';
import hilog from '@ohos.hilog';
import { TaskManager } from '../service/TaskManager';

export default class EntryAbility extends UIAbility {
  onWindowStageCreate(windowStage: window.WindowStage): void {
    windowStage.loadContent('pages/Index', (err) => {
      if (err.code) {
        hilog.error(0xD001, 'Magnet', 'loadContent failed: %{public}s', JSON.stringify(err));
      }
    });
  }

  onBackground(): void {
    // 退后台时保存 fastresume + RDB（M2）
    try {
      TaskManager.saveAll();
    } catch (e) {
      hilog.error(0xD001, 'Magnet', 'saveAll onBackground failed');
    }
  }
}
