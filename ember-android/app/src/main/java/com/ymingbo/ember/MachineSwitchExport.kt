package com.ymingbo.ember

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** Save the checked peripherals to separate documents in the selected folder. */
internal suspend fun saveMachineSwitchData(
    context: Context,
    folder: Uri,
    controller: EmulatorController,
    check: EmulatorController.SwitchCheck,
) {
    val stamp = tapeFileStamp()
    val resolver = context.contentResolver
    val parent = DocumentsContract.buildDocumentUriUsingTree(folder, DocumentsContract.getTreeDocumentId(folder))
    suspend fun create(mime: String, name: String, write: (Uri) -> Unit) = withContext(Dispatchers.IO) {
        val document = DocumentsContract.createDocument(resolver, parent, mime, name)
            ?: error("无法创建 $name")
        write(document)
    }
    for (slot in check.disks) {
        val disk = controller.diskExport(slot.index) ?: error("无法读取 ${'A' + slot.index} 驱软盘")
        create("application/octet-stream", "ember-disk-${'A' + slot.index}-$stamp.img") { uri ->
            val output = resolver.openOutputStream(uri) ?: error("无法打开软盘文件")
            output.use { it.write(disk.bytes) }
        }
        controller.markDiskExported(slot.index, disk)
    }
    if (check.printOutput) {
        val pages = controller.printerPagesForSwitch()
        check(pages.isNotEmpty()) { "无法读取打印记录" }
        create("application/pdf", "ember-print-$stamp.pdf") { uri ->
            val output = resolver.openOutputStream(uri) ?: error("无法打开打印文件")
            output.use { writePrintPdf(pages, it) }
        }
    }
    if (check.recording) {
        val recording = controller.recordingForSwitch()
        if (recording != null) {
            create("audio/mp4", "ember-tape-$stamp.m4a") { uri ->
                val error = TapeExport.encodeToM4a(context, recording.pcm, controller.tapeRecordingRate(), uri)
                check(error == null) { error.orEmpty() }
            }
            controller.markTapeExported(recording)
        }
    }
}
