<#
  卸载：停服务 → 摘开机钩子 → （可选）删 /data/local/printd
  用法：.\uninstall.ps1 -Device 192.168.10.21:5555 [-RemoveData]
#>
param(
  [string]$Device = '192.168.10.21:5555',
  [string]$Adb = 'adb',
  [string]$Root = '/system/xbin/subin',
  [switch]$RemoveData
)
$ErrorActionPreference = 'Stop'
function Sh([string]$c) { & $Adb -s $Device shell $c }
function AsRoot([string]$c) { & $Adb -s $Device shell "$Root -c '$c'" }

Write-Host "== 停服务"
AsRoot "pkill -f /data/local/printd/printd"

Write-Host "== 摘开机钩子"
AsRoot "mount -o rw,remount /system; if [ -f /data/local/tmp/install-recovery.orig.sh ]; then cp -f /data/local/tmp/install-recovery.orig.sh /system/etc/install-recovery.sh; chmod 644 /system/etc/install-recovery.sh; echo reverted; else echo 'no backup - 手工删 PRINTD_BOOT_HOOK 两行'; fi; sync; mount -o ro,remount /system"

if ($RemoveData) {
  Write-Host "== 删 /data/local/printd"
  AsRoot "rm -rf /data/local/printd"
}
Write-Host "完成。（电脑侧的打印机和端口不影响盒子使用，需要的话在设置里删掉）" -ForegroundColor Green
