# VC930x 厂商驱动与 RC06 算法库

驱动源码、头文件和库来自 `doc/C18/vc930x/drv_VC930x_sensor_v1.14.zip`。内核使用发行版 `KeilAC6_CM4_fshort_hard`，使用者应核对 Keil 工程的枚举、wchar 和浮点参数 ABI。

RC06 心率算法库的版本字符串与原产品配置中并存的算法库重名。以下命令从厂商原库生成共享模块使用的链接输入。归位时由已入库的 C18 库将同一符号从 `c18_vc930x_version_output` 迁移到通用名称，算法入口和实现保持原样。

```powershell
llvm-objcopy --redefine-sym pVersionOutput=vc930x_rc06_version_output lib_hr_vcHrXD01_RC06_keilM4_NA_01.lib lib_hr_vcHrXD01_RC06_keilM4_NA_01_vc930x.lib
```
