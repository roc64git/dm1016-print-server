<#
  电脑侧：建 raw/TCP-9100 端口 + 装打印机 + 装佳能驱动
  需要管理员权限运行。
  用法：
    .\windows-setup.ps1 -Ip 192.168.10.21 -DriverInf "C:\path\Driver\MG2400P6.inf"
    .\windows-setup.ps1 -Ip 192.168.10.21 -Test      # 顺便打一张测试页
#>
param(
  [string]$Ip = '192.168.10.21',
  [int]$Port = 9100,
  [string]$PrinterName = 'Canon MG2400 (DM1016)',
  [string]$DriverName = 'Canon MG2400 series Printer',
  [string]$DriverInf,
  [switch]$Test
)
$ErrorActionPreference = 'Stop'
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) { throw '请用管理员权限的 PowerShell 运行（打印驱动/端口都需要管理员）' }

$portName = "IP_$Ip"
$addr = $Ip

Write-Host "== 端口 $portName" -ForegroundColor Cyan
if (-not (Get-PrinterPort -Name $portName -ErrorAction SilentlyContinue)) {
  # Add-PrinterPort 的 -SNMP 是 uint 不是 bool，参数容易踩坑，直接走 WMI 最稳
  $t = ([wmiclass]'root/cimv2:Win32_TCPIPPrinterPort').CreateInstance()
  $t.Name = $portName
  $t.HostAddress = $addr
  $t.PortNumber = $Port
  $t.Protocol = 1          # 1 = RAW
  $t.SNMPEnabled = $false
  $t.Put() | Out-Null
  Write-Host "   已创建"
} else { Write-Host "   已存在" }

Write-Host "== 驱动 $DriverName" -ForegroundColor Cyan
if (Get-PrinterDriver -Name $DriverName -ErrorAction SilentlyContinue) {
  Write-Host "   已安装"
} elseif ($DriverInf) {
  if (-not (Test-Path $DriverInf)) { throw "找不到 INF：$DriverInf" }
  pnputil /add-driver $DriverInf /install
  Add-PrinterDriver -Name $DriverName
  Write-Host "   已安装"
} else {
  throw "系统里没有 '$DriverName' 驱动。给 -DriverInf 指向佳能解压包里的 MG2400P6.inf（64位）/ MG2400P3.inf（32位）"
}

Write-Host "== 打印机 $PrinterName" -ForegroundColor Cyan
if (Get-Printer -Name $PrinterName -ErrorAction SilentlyContinue) {
  Write-Host "   已存在"
} else {
  Add-Printer -Name $PrinterName -DriverName $DriverName -PortName $portName
  Write-Host "   已创建"
}

if ($Test) {
  Write-Host "== 打印测试页" -ForegroundColor Cyan
  $p = Get-CimInstance Win32_Printer -Filter "Name='$PrinterName'"
  $r = Invoke-CimMethod -InputObject $p -MethodName PrintTestPage
  Write-Host "   ReturnValue=$($r.ReturnValue)（0 = 已提交）"
  Write-Host "   出纸情况看盒子上 /data/local/printd/printd.log 是否 'job done: N bytes, rc=0'"
}
