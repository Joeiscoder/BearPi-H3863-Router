# BearPi H3863 · NAT512

把小熊派 H3863 用作 2.4 GHz Wi-Fi 上联与本地热点之间的 IPv4 网关。手机连接热点后，打开 **http://192.168.43.1/** 管理。无需云端服务。

> 这是基于 HiSpark fbb_ws63 的源码补丁仓库，不是完整 SDK，也不是可直接刷写的固件。请只在获准共享的网络中使用。上游网页认证仍由用户在上游的官方页面完成。

## 功能与边界

| 模块 | 能力 |
| --- | --- |
| NAT | 512 条共享映射，普通流量最多使用前 496 条，其余 16 条留给目标端口 53。256 项查找缓存，命中时仍核对连接信息。 |
| 设备 | DHCP 地址、MAC、备注、本机标识、断开与黑名单。黑名单是周期检查，不是接入前拦截。 |
| 管理 | 初次设置管理密码、修改上联与热点、保存配置、确认重启。写操作验证管理密码。 |
| 诊断 | 速率曲线、分设备统计、NAT 表满计数、DNS 请求与回复、内存和运行时间。 |

映射数不是设备数或带宽保证。当前主要支持 TCP/UDP，未提供通用 IPv6 转发或每设备 QoS。流量按 NAT 已转换的数据包统计，不代表实际送达。多设备持续播放性能仍需实测。

## 从源码构建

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

应用烧录包：D:\b5\output\ws63\fwpkg\ws63-liteos-app\ws63-liteos-app_load_only.fwpkg。仅在分区布局和启动镜像匹配的板上使用。烧录前备份自己的固件及配置，不要全片擦除。

## 首次使用与隐私

1. 没有已保存配置时，连接 BearPi-H3863-Test。初始热点密码由 Python secrets 随机生成，保存在 SDK 的 src/application/samples/wifi_test/softap_sample/local_wifi.h。每个准备好的 SDK 副本一份，并非每块板独立；不要分发共用同一密钥的固件。
2. 在可信环境中打开管理页，立即设置独立的管理密码，配置上联并更换热点密码，保存后确认重启。已有 NV 配置的设备可能继续使用旧热点和密码。
3. 只读状态及备注对热点内其他设备可见，管理页为 HTTP 明文。不要填写私人备注、复用重要密码或将服务暴露到公网。
4. **仅提交本仓库，不要上传准备好的 SDK、local_wifi.h、编译产物、Flash 备份、私有日志或个人配置。** 固件会包含启动热点密钥。公开版与私人版不应逐字节相同。

## 测试与目录

- overlay/：新增的网络、设备与管理服务源码；router.patch：SDK 集成差异。
- panel-v2/：离线管理页及测试。安装 Node.js 后运行 node panel-v2/test.cjs。
- nat512/traffic-tests/：Python RV32IM 指令模拟测试。将 riscv32-linux-musl-gcc 所在目录加入 PATH，或通过 TEST_CC 指定可执行文件，再运行 python nat512/traffic-tests/run.py。模拟测试不替代硬件验证。

## 第三方来源

基于 [HiSpark/fbb_ws63](https://atomgit.com/HiSpark/fbb_ws63) 的 Wi-Fi 示例和 lwIP。基线提交见构建命令。原 SDK、lwIP 和其他组件适用各自的版权和许可条款；参考上游 LICENSE、LICENSE.OpenSource 和文件头。本仓库未包含厂商完整 SDK、工具链或预编译库，未为新增代码指定统一开源许可证。
