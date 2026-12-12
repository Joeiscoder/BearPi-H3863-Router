# BearPi H3863 Router · NAT512

让小熊派 H3863 连接上游 2.4 GHz Wi-Fi，再开一个本地热点，手机和智能设备可以通过它联网。用手机浏览器管理，不需要云端服务。

**[下载可刷写固件 (.fwpkg)](https://github.com/Joeiscoder/BearPi-H3863-Router/releases/download/v2.1.0-rc1/BearPi-H3863-NAT512-v2.1.0-rc1.fwpkg)** · [发布说明与校验值](https://github.com/Joeiscoder/BearPi-H3863-Router/releases/tag/v2.1.0-rc1) · [全部版本](https://github.com/Joeiscoder/BearPi-H3863-Router/releases)

> **v2.1.0-rc1 预发布版**：已编译、解析烧录包并通过离线测试。公开版改为首次配置时在板端生成临时热点密码，此流程尚未在实板验证。不是出厂全量恢复包。

## 直接刷机，无需编译

适用于与本项目分区布局一致的 BearPi H3863（WS63，4 MiB Flash）。需要 USB 数据线、WS63 烧录工具和串口终端。刷机前备份原固件和配置。不确定板型或分区时请先核对，不要全片擦除。

1. 下载上面的 **.fwpkg**。GitHub 自动生成的 Source code (zip / tar.gz) 是源码，不能直接刷。可用 PowerShell 的 Get-FileHash 命令与发布页 SHA256SUMS.txt 核对。
2. 连接开发板，确认串口号，关闭占用该串口的程序。使用 HiSpark 烧录工具选择 WS63 和下载的固件，使用普通烧录模式。已安装 fbb 的用户也可以在下载目录执行下方命令，把 COM5 替换为实际端口。
3. 工具提示等待复位时，短按一次 RST。保持供电，等待成功提示。包内只有加载器和应用镜像，应用写入地址为 0x00230000，不包含 NV 配置镜像。

~~~powershell
fbb flash -c ws63 -p COM5 --baud 460800 -f .\BearPi-H3863-NAT512-v2.1.0-rc1.fwpkg --manual-reset --timeout 180
~~~

## 首次连接

**如果之前已经配置过路由器**，请先连接原来保存的热点。升级不是恢复出厂设置，已有有效配置时不会输出旧密码。

1. 未配置的板子：烧录工具退出后，用串口终端打开调试口，设置 **115200、8N1、无流控**，按一下 RST。查找以 **[SETUP] BearPi-H3863-Test WiFi:** 开头的行，冒号后是 16 位临时热点密码。未保存无线配置前，每次复位都会重新生成。不要公开这行日志。
2. 手机连接 **BearPi-H3863-Test**，打开 **[http://192.168.43.1/](http://192.168.43.1/)**，使用 HTTP 而非 HTTPS。先创建管理密码，再填写上游 Wi-Fi 和自己的热点名称、密码。
3. 保存后重启，手机改连新热点。如果上游需要网页认证，请在授权网络的官方页面完成登录，不要把门户账号密码填入路由器管理页。

管理页使用 HTTP。请在可信环境中首次配置，管理密码不要与其他账号共用。热点内设备可查看只读状态与备注。

## 功能与限制

| 功能 | 说明 |
| --- | --- |
| IPv4 转发 | TCP / UDP 共 512 条映射，最后 16 条专供目标端口 53，另有 256 项快速查找缓存 |
| 设备管理 | IP、MAC、备注、本机标识、断开和黑名单；黑名单为周期检查 |
| 无线与系统 | 修改上联和热点、断电保存、修改管理密码、网页重启、LED 状态 |
| 诊断 | 每台设备的速率和流量、NAT 占用、DNS 回包、路由错误和可用内存 |

512 是共享连接表容量，不是可接入设备数。普通连接最多可用 496 条，所以表满丢包可能早于 512 出现。流量按 NAT 已转换的数据包统计，不代表成功送达。没有逐设备限速或通用 IPv6 转发，实际吞吐量取决于上联与无线环境。

## 常见问题

- **没有看到临时密码？** 检查是否已有配置、是否打开正确的调试串口。460800 是烧录速率，不是调试速率。若看到 random source unavailable，板子不会启用无密码热点。
- **手机提示没有互联网？** 选择保持连接，暂时关闭移动数据，再访问上面的本地管理地址。上联获得 IP 不等于网页认证已通过。
- **视频卡顿？** 查看「网络诊断」中的表满丢包是否持续增加，同时检查上联信号和 DNS 回复。历史计数不等于当前故障。

## 开发者：从源码构建

准备 Windows、Python 3.11、Git、Git LFS 和已配置好 WS63 编译环境的 HiSpark Studio / fbb。使用短路径，避免 Windows 路径过长。以下 PowerShell 命令在本仓库根目录执行。SDK 请放在本仓库之外，使用空目录，不要使用已有开发工程。

~~~powershell
git lfs install
git clone https://atomgit.com/HiSpark/fbb_ws63.git D:\bp5
git -C D:\bp5 checkout --detach aef5aca168ea0c067729dc66277c740827dd04c9
git -C D:\bp5 lfs pull
python prepare.py D:\bp5
# 使用全新的短路径；复制的是已打补丁的 src，不是 GitHub 仓库
if (Test-Path D:\b5) { throw "请选择另一个未使用的短路径" }
robocopy D:\bp5\src D:\b5 /E /XD D:\bp5\src\output /NFL /NDL /NJH /NJS /MT:12
if ($LASTEXITCODE -gt 7) { throw "复制 SDK 失败" }
fbb build --sdk-dir D:\b5 -j 12 ws63-liteos-app
~~~

每步成功再继续。Windows 上长路径可能触发 GCC CreateProcess 错误，建议构建路径限制为盘符加两字符。不要提交 D:\b5 或 D:\bp5。SDK 的 LFS 库未下载完整时，请先补齐。prepare.py 只需运行一次：检查版本、应用 router.patch、复制 overlay、生成管理页和私有初始密钥。重新构建无需重复应用补丁；修改前端后先运行：

~~~powershell
python panel-v2/embed.py D:\b5
~~~

生成文件：D:/b5/output/ws63/fwpkg/ws63-liteos-app/ws63-liteos-app_load_only.fwpkg。只发布核对过的应用包，不上传 SDK、设备 Flash 备份或串口日志。

## 测试与目录

- overlay/：新增的网络、设备与管理服务源码；router.patch：SDK 集成差异。
- panel-v2/：离线管理页及测试。安装 Node.js 后运行 node panel-v2/test.cjs。
- nat512/traffic-tests/：Python RV32IM 指令模拟测试。将 riscv32-linux-musl-gcc 所在目录加入 PATH，或通过 TEST_CC 指定可执行文件，再运行 python nat512/traffic-tests/run.py。模拟测试不替代硬件验证。

## 第三方来源

基于 [HiSpark/fbb_ws63](https://atomgit.com/HiSpark/fbb_ws63) 的 Wi-Fi 示例和 lwIP。基线提交见构建命令。原 SDK、lwIP 和其他组件适用各自的版权和许可条款；参考上游 LICENSE、LICENSE.OpenSource 和文件头。本仓库未包含厂商完整 SDK、工具链或预编译库，未为新增代码指定统一开源许可证。
