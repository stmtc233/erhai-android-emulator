`release/package.sh` 需要的官方信息，这样在 GitHub 上打包时不用下载官方模拟器：

- `NOTICE.txt`、`NOTICE.csv`：官方模拟器 37.3.10 自带的许可清单，原样复制。
- `source.properties`：只有版本号和 BuildId 两行，与官方文件里的值相同。

换官方版本时，三个文件一起换。
