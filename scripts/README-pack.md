# 服务端镜像打包

## 为什么需要这个脚本

本机（`rjkf` 工作容器）**没有 Docker**：`docker`、`podman`、`buildah`、`skopeo`、
`nerdctl`、`ctr`、`crane` 全部不存在，`/var/lib/docker`、`/run/docker.sock` 也都没有。
容器内也没有特权 `unshare`，跑不起守护进程。

所以从 3.16.35 起，所有 `ihw-server-*-linux-amd64.tar.gz` 都是**手工拼装
`docker save` 格式**产出的，不是 `docker build`。手工拼装多次出错（3.16.77 连错三版），
本脚本把流程固化，并复刻 `docker load` 的**全部**校验规则。

## 用法

```sh
cd projects/ember-web

# 打包新版本（自动取现存最高版本作基线）
./scripts/pack_ihw_image.py --version 3.16.78

# 指定基线
./scripts/pack_ihw_image.py --version 3.16.78 --base 3.16.77

# 只打指定文件（默认取 Dockerfile 最后一个 COPY 的文件列表）
./scripts/pack_ihw_image.py --version 3.16.78 --files zmodem.py web_server.py

# 校验已有包（不打包）
./scripts/pack_ihw_image.py --version 3.16.78 --verify-only
```

成功时输出：

```
OK  ihw-server-3.16.78-linux-amd64.tar.gz
    49.1 MB, 31 layers
    sha256 b7150ff66a134101485576267b4850814eaa470053efb7a187aa5f02c74d54ed
    /app/working/workspaces/rjkf/projects/ember-web/dist-packages/...
```

## 脚本做了什么

以**上一版包**为基线，追加**一个**应用层（与历次做法一致），然后重写 Docker
会交叉校验的全部记账：

| 序号 | 校验项 | 说明 |
|---|---|---|
| 1 | `layers/<sha256>.tar` | 层**文件**名必须等于文件自身的 SHA-256 |
| 2 | `<sha256>.json` | config 文件名必须等于 config **内容**的 SHA-256 |
| 3 | `rootfs.diff_ids` | 每一项必须等于对应层**解压后** tar 的 SHA-256 |
| 4 | `manifest.json` | `Layers`/`Config` 路径、`RepoTags` |
| 5 | `history` | 追加一条，不带 `layer` 字段 |
| 6 | 外层 tar 条目 | **不得有 `./` 前缀**、不得有裸 `layers/` 目录条目 |
| 7 | 层文件集合 | 不得有多余未引用的层，也不得缺失被引用的层 |
| 8 | 镜像内容 | 叠加全部层后，应用文件必须与 `ihw-server/` **逐字节相同** |

第 3 项和第 6 项正是 3.16.77 导入失败的根因，之前手工拼装时都漏掉了。

脚本**不会**在一致性校验失败时产出文件——失败即删包并返回非零。

## 历次事故对照

| 事故版本 | 症状 | 脚本会拦在哪一项 |
|---|---|---|
| 3.16.77 第 1 版 | `gzip: stdin: not in gzip format` | 第 6 项（不是 gzip） |
| 3.16.77 第 2 版 | `docker load` 拒绝，路径匹配不上 | 第 6 项（`./` 前缀） |
| 3.16.77 第 3 版 | `docker load` 拒绝，层校验失败 | 第 3 项（`diff_ids` 未同步） |

## 注意

- 脚本从 `ihw-server/Dockerfile` 的最后一个 `COPY <files> ./` 读取文件清单，
  所以 **Dockerfile 和打包内容不会漂移**。改 Dockerfile 即改打包内容。
- `vendor/` 下的 Python 依赖**来自历史层**，不在 `ihw-server/` 目录里，脚本不会动它们。
- 每版追加一层会让层数线性增长（3.16.78 已是 31 层）。层数增长本身不影响
  正确性，但真要压缩层数只能靠一次真实的 `docker build`——本机做不到。
- **打包前必须先把 `ihw-server/` 源码改到位再打包。** 脚本会校验镜像内容与源码
  逐字节一致，源码动过而镜像没重打会直接报错。
