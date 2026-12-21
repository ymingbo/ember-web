package com.ymingbo.ember

import org.json.JSONArray

/**
 * 内置机型清单（assets/roms/machines.json，与 Web 版同源）。
 *
 * 每条：`file` ROM 文件、`label` 显示名、`group` 分组、`machine` 学习机型号名
 * （有 machine 的是学习机，走 loadRomAsMachine；没有的是 FC 卡带，核心按 mapper 自动分流）。
 */
data class MachineEntry(
    val file: String,
    val label: String,
    val group: String,
    val machine: String?,
) {
    /** 是否学习机（需要指定机型名）。 */
    val isLearningMachine: Boolean get() = !machine.isNullOrEmpty()

    /** 载入该机型并上电。 */
    fun loadInto(controller: EmulatorController, bootDisk: String? = null) {
        if (isLearningMachine) {
            // 学习机：loadMachine 收资产路径，内部读取并按机型名装配。
            controller.loadMachine("roms/$file", machine!!, bootDisk)
        } else {
            // FC 卡带：核心按 mapper 自动分流。
            val rom = runCatching { controller.readAsset("roms/$file") }
                .onFailure { controller.reportError("读取 ROM 失败：${it.message}") }
                .getOrNull() ?: return
            controller.loadCartridge(rom, label)
        }
    }

    companion object {
        fun load(controller: EmulatorController): List<MachineEntry> = runCatching {
            val text = controller.readAsset("roms/machines.json").toString(Charsets.UTF_8)
            val array = JSONArray(text)
            (0 until array.length()).map { index ->
                val item = array.getJSONObject(index)
                MachineEntry(
                    file = item.getString("file"),
                    label = item.getString("label"),
                    group = item.optString("group", ""),
                    machine = item.optString("machine", "").ifEmpty { null },
                )
            }
        }.getOrDefault(emptyList())

        /**
         * 由资产路径反查显示名。`roms/yuxing_v9.2-f.rom` -> `裕兴 V9.2 · F型卡`。
         *
         * 下拉框要回显「现在选的是哪一项」，只能靠文件名反查 label；
         * 找不到时返回 null，调用方退回显示文件名本身。
         */
        fun labelOf(assetPath: String): String? {
            val file = assetPath.substringAfterLast('/')
            return cachedLabels[file]
        }

        /** 目录在后台加载后填充缓存，供模拟线程按文件名查询。 */
        @Volatile
        private var cachedLabels: Map<String, String> = emptyMap()

        fun rememberLabels(entries: List<MachineEntry>) {
            cachedLabels = entries.associate { it.file to it.label }
        }

        /** 按 group 分组（保持清单原顺序）。 */
        fun grouped(entries: List<MachineEntry>): List<Pair<String, List<MachineEntry>>> {
            val order = LinkedHashMap<String, MutableList<MachineEntry>>()
            for (entry in entries) {
                val key = entry.group.ifEmpty { "其他" }
                order.getOrPut(key) { mutableListOf() }.add(entry)
            }
            return order.map { it.key to it.value }
        }
    }
}
