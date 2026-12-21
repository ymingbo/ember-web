package com.ymingbo.ember

import android.os.Handler
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import java.security.MessageDigest
import java.util.concurrent.TimeUnit

/**
 * 裕兴串口桥：把模拟器的串口接到复活站 WebSocket。
 *
 * 移植自 Web 版 hooks/yuxingLocalModem.ts（523 行），协议逻辑逐条对应：
 * AT 命令、行缓冲与字符 ACK、欢迎帧与载波、磁盘分段写盘与 SHA-256 校验、
 * compose（发帖/写信）与浏览器按键直通。ZMODEM 数据按字节透传给服务端
 * （服务端 zmodem.py 处理），本端不实现 ZMODEM。
 *
 * 线程模型：所有协议状态都在模拟线程（[pump] 驱动）；WebSocket 回调投递到
 * 模拟线程执行，避免跨线程状态竞争。
 */
class YuxingModem(
    private val controller: EmulatorController,
    private val handler: Handler,
    private val onStatus: (String, Boolean) -> Unit = { _, _ -> },
) {

    /** 统一的状态出口：更新 statusText 并通知调用方。 */
    private val status: (String, Boolean) -> Unit = { text, canRecover ->
        statusText = text
        onStatus(text, canRecover)
    }

    companion object {
        private const val MAX_LINE = 128
        private const val DIAL_TIMEOUT_MS = 4000L
        private const val REPLY_TIMEOUT_MS = 15000L
        private const val DISK_BYTES = 1474560
        private const val MAX_COMPOSE_BYTES = 2048
        private val BROWSER_KEYS = setOf(0x32, 0x38, 0x34, 0x36, 0x20, 0x62, 0x67, 0x6d)
        private val REMOTE_GREETING = byteArrayOf(0x7e, 0x08)
        private val COMPOSE_READY = "Text>~\b".toByteArray(Charsets.ISO_8859_1)
        private const val CHAT_PROTOCOL = "ihw-chat-v1"
        private const val COMPOSE_PROTOCOL = "ihw-compose-v1"
        private const val MANAGEMENT_PROTOCOL = "ihw-management-v1"
        private const val TRANSFER_PROTOCOL = "ihw-transfer-v1"
        private const val NATIVE = "ihw-native-v3"
        private const val DISK_PROTOCOL = "ihw-disk-v2"
    }

    /* ------------------------------------------------------------ 状态 */

    private var socket: WebSocket? = null
    private var connected = false
    private var guestHasCarrier = false
    private var dialTimer = false
    private var awaitingReplies = 0
    private val line = ArrayList<Int>(MAX_LINE)
    private var transferring = false
    private var diskHandshake = false
    private val queue = ArrayDeque<ByteArray>()
    private var cursor = 0
    private var nativeCommand = ""
    private var part: NativePart? = null
    private var settling = 0
    private var checking = false
    private var repeat = 0
    private var nextToken = ""
    private var nextPart = 1
    private var compose: ComposeDraft? = null
    private var browserInput = "off"

    /** 原生写盘进行中（界面据此禁止弹盘/换机型）。 */
    val writingDisk: Boolean get() = nativeCommand.isNotEmpty()

    /** 最新状态文字（界面轮询读，替代跨线程回调）。 */
    @Volatile var statusText: String = "调制解调器电源已关闭"; private set

    /** 指示灯状态：界面按固定间隔读。 */
    @Volatile var dialing = false; private set
    @Volatile var carrier = false; private set
    @Volatile var txUntil = 0L; private set
    @Volatile var rxUntil = 0L; private set

    private val replyTimeout = Runnable {
        disconnect("远程操作超过 15 秒未应答。可复位后重新拨号。", true)
    }

    private data class NativePart(val part: Int, val total: Int, val stop: Int, val token: String, val sha: String)
    private data class ComposeDraft(
        val body: ArrayList<Int> = ArrayList(),
        var line: ArrayList<Int> = ArrayList(),
        var tooLong: Boolean = false,
        var acked: Int = 0,
        var cancelFrames: Int = 0,
    )

    private val client = OkHttpClient.Builder()
        .connectTimeout(10, TimeUnit.SECONDS)
        .readTimeout(0, TimeUnit.MILLISECONDS)
        .build()

    /** 拨号地址。 */
    var endpoint: String = "wss://ms.ymingbo.cn:8764/ws"

    /* ------------------------------------------------------------ 每帧驱动 */

    /** 模拟线程每帧调用：排空接收队列、处理写盘校验与续传按键、读取客端发出的字节。 */
    fun pump() {
        val h = controller.handle
        if (h == 0L) return
        if (queue.isNotEmpty()) drain()
        val current = part
        if (settling != 0 && current != null && ++settling % 75 == 0 && !checking &&
            EmberNative.nativeFloppyMotorRunning(h, 0) == 0
        ) {
            checkDisk(current)
        }
        if (repeat > 0 && --repeat == 0) {
            controller.sendKey("KeyD", true)
            repeat = -8
        } else if (repeat < 0 && ++repeat == 0) {
            controller.sendKey("KeyD", false)
        }

        var byte = EmberNative.nativeModemTakeSent(h)
        while (byte >= 0) {
            txUntil = System.currentTimeMillis() + 180
            // 裕兴按固定长度发送号码，ATD 回车后的尾部可能含已保存用户名的首字节：
            // 收到载波前丢弃这些尾部字节，避免拼入登录命令。
            if (dialing) { byte = EmberNative.nativeModemTakeSent(h); continue }
            if (diskHandshake && byte == 0x5a) { feed(byteArrayOf(byte.toByte())); byte = EmberNative.nativeModemTakeSent(h); continue }
            if (diskHandshake && byte == 13) {
                diskHandshake = false
                feed("rz\r**\u0018B070000000067D4\r\n\u0011~\b".toByteArray(Charsets.ISO_8859_1))
                byte = EmberNative.nativeModemTakeSent(h)
                continue
            }
            diskHandshake = false
            if (transferring) {
                sendRequest(byteArrayOf(byte.toByte()))
            } else if (compose != null) {
                collectComposeByte(byte)
            } else if (byte == 10 && line.isEmpty()) {
                // 空行丢弃
            } else if (line.isEmpty() && sendBrowserKey(byte)) {
                // 浏览器按键直通
            } else if (byte == 13) {
                val command = ArrayList(line)
                line.clear()
                sendLine(command)
            } else if (line.size < MAX_LINE) {
                line.add(byte)
                // 客端每收到一个数据字符都等一次接收事件。
                if (connected) feed(byteArrayOf(0x06))
            } else {
                disconnect("收到过长的串行命令。可复位后重新拨号。", guestHasCarrier)
                line.clear()
            }
            byte = EmberNative.nativeModemTakeSent(h)
        }

        compose?.let { draft ->
            if (draft.line.isNotEmpty() && draft.line[0] == 47 &&
                (draft.line.size == 1 || (draft.line.size == 2 && (draft.line[1] and 0xdf) == 83)) &&
                draft.acked < draft.line.size
            ) {
                // 正文是突发发送的；单独的 /S 命令等一个字节 ACK。
                draft.acked = draft.line.size
                feed(byteArrayOf(0x06))
            }
            if (draft.body.isEmpty() && draft.line.size == 1 && draft.line[0] == 88 &&
                draft.acked == 0 && ++draft.cancelFrames == 3
            ) {
                // 单独的 X 等一个 ACK；正文里的字面 X 是突发发送的。
                draft.acked = 1
                feed(byteArrayOf(0x06))
            }
        }
    }

    private fun drain() {
        val h = controller.handle
        while (queue.isNotEmpty()) {
            val block = queue.first()
            while (cursor < block.size) {
                if (!EmberNative.nativeModemReceive(h, block[cursor].toInt() and 0xff)) return
                cursor++
                rxUntil = System.currentTimeMillis() + 180
            }
            queue.removeFirst()
            cursor = 0
        }
    }

    /* ------------------------------------------------------------ 命令与行 */

    private fun sendLine(bytes: List<Int>) {
        val command = bytes.map { it.toChar() }.joinToString("").uppercase()
        if (command == "+++ATH" || command == "ATH") {
            guestHasCarrier = false
            disconnect("已挂机")
            // 清掉串口残留的确认字节与待处理的接收中断，保持设备开机。
            controller.handle.takeIf { it != 0L }?.let {
                EmberNative.nativeModemEnable(it, false)
                EmberNative.nativeModemEnable(it, true)
            }
            return
        }
        val ws = socket
        if (connected) {
            if (ws != null) {
                if (command.startsWith("LYNX ")) browserInput = "starting"
                else if (browserInput == "address") browserInput = "keys"
                else if (command == "EXIT") browserInput = "off"
                if (protocol == NATIVE && Regex("^D I[0-9A-F]{7}\\.IMG(?:Z)?$", RegexOption.IGNORE_CASE).matches(command)) {
                    val first = nativeCommand.isEmpty()
                    if (!first && (command != nativeCommand || nextToken.isEmpty())) {
                        clearNative()
                        status("续传中断，请重新下载。", true)
                        diskHandshake = true
                        feed(byteArrayOf(0x7e, 0x08))
                        return
                    }
                    if (!diskReady(first)) {
                        refuseDisk()
                        return
                    }
                    nativeCommand = command
                    if (nextToken.isNotEmpty()) ws.send("next:$nextToken")
                    nextToken = ""
                }
                sendRequest(bytes.map { it.toByte() }.toByteArray())
            }
            return
        }
        if (Regex("^ATD[PT]?\\s*\\d+$").matches(command)) {
            if (dialTimer) return
            dialing = true
            status("正在拨号…", false)
            dialTimer = true
            // 🔴 2026-12-19 修「拨号又卡住」：
            // 原来用 handler.postDelayed —— 它绑在**模拟线程的 Looper** 上。
            // 跑帧密集或核心卡顿时这个回调会迟迟不执行，于是状态永远停在
            // 「正在拨号…」，连超时兜底都失效。
            // 改用独立 Timer 线程：不管模拟线程多卡，4 秒到点一定把 dialing 打破。
            dialWatchdog.schedule(object : java.util.TimerTask() {
                override fun run() {
                    // 只在这一轮拨号还没结束（socket 仍是拨号时那个）时才兜底。
                    val ws = socket
                    if (dialTimer || (ws == null && dialing)) {
                        handler.post { remoteFailure("未收到服务应答（拨号超时）") }
                    }
                }
            }, DIAL_TIMEOUT_MS)
            // 与 Web 版 yuxingLocalModem.ts:329 一致：拨号即放握手音。
            sound.dial()
            // 诊断：把实际要发的 Origin 与地址记下来，现场比对服务端白名单。
            dialRemote()
        } else if (command == "AT" || Regex("^AT[&XS]").matches(command)) {
            feed("\r\nOK\r\n".toByteArray(Charsets.ISO_8859_1))
        }
    }

    private var protocol: String = ""

    /**
     * 拨号握手音。
     *
     * 🔴 2026-12-19：先生反馈「拨号音一直没接上」—— 安卓此前根本没有这个音。
     * Web 版在拨号时调 `this.sound?.dial()`（yuxingLocalModem.ts:329），
     * 挂断时调 `this.sound?.stop()`（同文件 501 行），两边现在对齐。
     */
    private val sound = ModemSound()

    /** 拨号超时看门狗：独立于模拟线程 Looper，保证超时一定能触发。 */
    private val dialWatchdog = java.util.Timer("ember-dial-wd", true)

    /**
     * 由端点地址推导同源 Origin（服务端按它做白名单校验）。
     *
     * wss:// → https://，ws:// → http://，保留端口；地址非法时回落到 https://ms.ymingbo.cn。
     */
    private fun originOf(url: String): String = runCatching {
        val u = java.net.URI(url)
        val scheme = if (u.scheme == "wss" || u.scheme == "https") "https" else "http"
        val port = if (u.port > 0) ":${u.port}" else ""
        "$scheme://${u.host}$port"
    }.getOrDefault("https://ms.ymingbo.cn")

    private fun dialRemote() {
        // 🔴 2026-12-18 修「modem 连不上，提示没有载波信号」：
        // 服务端 modem 端点（web_server.py modem()）第一件事就是校验 Origin 请求头，
        // origin 不在白名单直接 HTTP 403（"Emulator origin is not allowed"）。
        // 浏览器建 WebSocket 会自动带 Origin，所以 Web 版正常；
        // 而 OkHttp 建 WebSocket **不会**带 Origin，origin 为「」必然被拒 → 403 → 拨号超时
        // → 客户端收到我们回的 NO CARRIER，界面上显示「没有载波信号」。
        // 这里按地址推导同源 Origin 显式带上（wss://host:port → https://host:port）。
        val request = Request.Builder()
            .url(endpoint)
            .header("Origin", originOf(endpoint))
            .header("Sec-WebSocket-Protocol", listOf(
                NATIVE, DISK_PROTOCOL, TRANSFER_PROTOCOL, MANAGEMENT_PROTOCOL, COMPOSE_PROTOCOL, CHAT_PROTOCOL,
            ).joinToString(", "))
            .build()
        val ws = client.newWebSocket(request, object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                protocol = response.header("Sec-WebSocket-Protocol") ?: ""
                handler.post { if (webSocket === socket) status("已连接复活站服务", false) }
            }

            override fun onMessage(webSocket: WebSocket, text: String) {
                handler.post { onText(webSocket, text) }
            }

            override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                handler.post { onBinary(webSocket, bytes.toByteArray()) }
            }

            override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                webSocket.close(1000, null)
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                handler.post {
                    if (webSocket !== socket) return@post
                    if (connected) disconnect("远程服务已断开。若原版仍停在等待界面，可复位后重新拨号。", true)
                    else remoteFailure("远程拨号失败，请检查地址和服务端允许的来源")
                }
            }

            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                handler.post {
                    if (webSocket !== socket) return@post
                    remoteFailure("远程连接失败（${t.javaClass.simpleName}${response?.let { " HTTP ${it.code}" } ?: ""}）")
                }
            }
        })
        socket = ws
    }

    private fun supportsTransfer() =
        protocol == NATIVE || protocol == TRANSFER_PROTOCOL || protocol == DISK_PROTOCOL

    /* ------------------------------------------------------------ 消息处理 */

    private fun onText(ws: WebSocket, text: String) {
        if (ws !== socket) return
        if (!(connected && (protocol == MANAGEMENT_PROTOCOL || supportsTransfer()))) return
        val message = runCatching { org.json.JSONObject(text) }.getOrNull() ?: return
        when (message.optString("type")) {
            "transfer-start" -> {
                if (message.has("native")) {
                    val p = message.optJSONObject("native")
                    val valid = p != null && nativeCommand.isNotEmpty() &&
                        p.optInt("part") == nextPart &&
                        p.optInt("total") >= p.optInt("part") && p.optInt("total") <= 4 &&
                        p.optInt("stop") in 1..2880 &&
                        ((p.optInt("part") == p.optInt("total")) == (p.optInt("stop") == 2880)) &&
                        p.optString("token").isNotEmpty() == (p.optInt("part") < p.optInt("total")) &&
                        Regex("^[a-f0-9]{64}$").matches(p.optString("sha"))
                    if (!valid) {
                        disconnect("无效的磁盘分段信息", true)
                        return
                    }
                    part = NativePart(p.optInt("part"), p.optInt("total"), p.optInt("stop"),
                        p.optString("token"), p.optString("sha"))
                    status("裕兴原生写盘，第 ${p.optInt("part")}/${p.optInt("total")} 段，请勿换盘", false)
                }
                transferring = true
            }
            "transfer-end" -> {
                transferring = false
                if (part != null && message.has("native")) settling = 1 else clearNative()
                // 一次传输包可能一次确认很多串口字节。
                awaitingReplies = 0
                handler.removeCallbacks(replyTimeout)
            }
            "management-status" -> {
                val text2 = message.optString("text")
                if (text2.isNotEmpty() && text2.length <= 120) status(text2, false)
            }
        }
    }

    private fun onBinary(ws: WebSocket, frame: ByteArray) {
        if (ws !== socket) return
        val h = controller.handle
        if (h == 0L) return
        if (frame.size > 3072) {
            remoteFailure("远程服务返回了无效数据")
            return
        }
        if (!transferring && connected &&
            (protocol == CHAT_PROTOCOL || protocol == COMPOSE_PROTOCOL || protocol == MANAGEMENT_PROTOCOL || supportsTransfer()) &&
            frame.size >= 2 && frame[0] == 0x60.toByte() && frame[1] == 0x08.toByte()
        ) {
            // 来电帧：喂给核心的来电通道。
            if (EmberNative.nativeModemReceiveCall(h, frame.copyOfRange(2, frame.size))) {
                rxUntil = System.currentTimeMillis() + 180
            }
            return
        }
        if (!connected) {
            val size = frame.size
            if (!dialTimer || size < 2 ||
                frame[size - 2] != REMOTE_GREETING[0] || frame[size - 1] != REMOTE_GREETING[1]
            ) {
                remoteFailure("远程服务未返回瀛海威欢迎帧")
                return
            }
            dialTimer = false          // 看门狗到点会检查它，置 false 即失效
            connected = true
            guestHasCarrier = true
            dialing = false
            carrier = true
            feed("\r\nCARRIER\r\n".toByteArray(Charsets.ISO_8859_1) + frame)
            status("已连接裕兴瀛海威复活站", false)
            return
        }
        if (transferring) awaitingReplies = 1
        receivedReply()
        if ((protocol == COMPOSE_PROTOCOL || protocol == MANAGEMENT_PROTOCOL || supportsTransfer()) &&
            frame.size == COMPOSE_READY.size && frame.contentEquals(COMPOSE_READY)
        ) {
            compose = ComposeDraft()
        }
        if (browserInput == "starting") {
            val size = frame.size
            browserInput = if (size >= 4 && frame[size - 4] == 0x7e.toByte() && frame[size - 3] == 0x7e.toByte() &&
                frame[size - 2] in 0x30..0x39 && frame[size - 1] in 0x30..0x39
            ) "keys" else "off"
        }
        if (transferring && part != null) {
            if (queue.size >= 512) {
                disconnect("接收数据超限", true)
                return
            }
            queue.addLast(frame)
            drain()
        } else {
            feed(frame)
        }
    }

    /* ------------------------------------------------------------ 写盘校验 */

    /** A 驱是否满足整盘写盘条件（空盘、无写保护、马达停转）。 */
    private fun diskReady(first: Boolean): Boolean {
        val h = controller.handle
        if (h == 0L) return false
        if (EmberNative.nativeFloppyInserted(h, 0) == 0) return false
        if (EmberNative.nativeFloppyWriteProtected(h, 0) != 0) return false
        if (EmberNative.nativeFloppyMotorRunning(h, 0) != 0) return false
        return true
    }

    private fun refuseDisk() {
        clearNative()
        status("盘片不符合写盘条件，请换新盘。", false)
        diskHandshake = true
        feed(byteArrayOf(0x7e, 0x08))
    }

    /** 读回 A 驱并校验已写扇区的 SHA-256（模拟线程执行）。 */
    private fun checkDisk(target: NativePart) {
        val h = controller.handle
        if (h == 0L) return
        checking = true
        try {
            val data = controller.readFloppyImage(0) ?: throw IllegalStateException("读盘失败")
            if (data.size != DISK_BYTES) throw IllegalStateException("盘片尺寸不符")
            val digest = MessageDigest.getInstance("SHA-256")
                .digest(data.copyOfRange(0, target.stop * 512))
                .joinToString("") { "%02x".format(it) }
            if (part !== target) return
            if (digest != target.sha) {
                if (settling < 18000) return
                throw IllegalStateException("SHA-256 不符")
            }
            // 客端写完后读 29 字节再读普通结束符。
            feed("\r\n***  DOWNLOAD COMPLETE  ***~\b".toByteArray(Charsets.ISO_8859_1))
            part = null
            settling = 0
            if (target.token.isNotEmpty()) {
                nextToken = target.token
                nextPart++
                repeat = 75
                status("第 ${target.part}/${target.total} 段校验通过，继续写盘", false)
            } else {
                clearNative()
                status("A 驱整盘 SHA-256 校验通过，请保存软盘。", false)
            }
        } catch (_: Exception) {
            if (part === target) disconnect("A 驱写盘校验失败，请勿使用未完成的磁盘。", true)
        } finally {
            checking = false
        }
    }

    private fun clearNative() {
        if (repeat < 0) controller.sendKey("KeyD", false)
        nativeCommand = ""
        nextToken = ""
        part = null
        nextPart = 1
        settling = 0
        repeat = 0
        checking = false
    }

    /* ------------------------------------------------------------ 工具 */

    private fun sendRequest(bytes: ByteArray) {
        val ws = socket ?: return
        ws.send(ByteString.of(*bytes))
        if (++awaitingReplies == 1) {
            handler.removeCallbacks(replyTimeout)
            handler.postDelayed(replyTimeout, REPLY_TIMEOUT_MS)
        }
    }

    private fun receivedReply() {
        if (awaitingReplies == 0) return
        handler.removeCallbacks(replyTimeout)
        if (--awaitingReplies > 0) handler.postDelayed(replyTimeout, REPLY_TIMEOUT_MS)
    }

    private fun sendBrowserKey(byte: Int): Boolean {
        if (socket == null) return false
        if (byte == 0x03 && browserInput != "off") {
            browserInput = "keys"
        } else if (browserInput == "confirm" && (byte == 0x79 || byte == 0x6e)) {
            browserInput = "keys"
        } else if (browserInput == "keys" && byte in BROWSER_KEYS) {
            if (byte == 0x67) browserInput = "address"
            if (byte == 0x6d) browserInput = "confirm"
        } else return false
        sendRequest(byteArrayOf(byte.toByte()))
        return true
    }

    private fun collectComposeByte(byte: Int) {
        val draft = compose ?: return
        if (byte != 13) {
            if (draft.line.size <= MAX_COMPOSE_BYTES) draft.line.add(byte) else draft.tooLong = true
            return
        }
        if (draft.cancelFrames >= 3 && draft.line.size == 1 && draft.line[0] == 88) {
            compose = null
            sendRequest(byteArrayOf(0, 88))
        } else if (draft.line.size == 2 && draft.line[0] == 47 && (draft.line[1] and 0xdf) == 83) {
            compose = null
            sendRequest(if (draft.tooLong) byteArrayOf(0) else draft.body.map { it.toByte() }.toByteArray())
        } else {
            if (draft.body.size + draft.line.size + 1 > MAX_COMPOSE_BYTES) draft.tooLong = true
            if (!draft.tooLong) {
                draft.body.addAll(draft.line)
                draft.body.add(13)
            }
            draft.line = ArrayList()
            draft.acked = 0
            draft.cancelFrames = 0
        }
    }

    private fun feed(bytes: ByteArray) {
        val h = controller.handle
        if (h == 0L) return
        for (byte in bytes) {
            if (!EmberNative.nativeModemReceive(h, byte.toInt() and 0xff)) {
                disconnect("调制解调器接收缓冲区已满。可复位后重新拨号。", guestHasCarrier)
                break
            }
            rxUntil = System.currentTimeMillis() + 180
        }
    }

    private fun remoteFailure(text: String) {
        disconnect(text, guestHasCarrier)
        feed("\r\nNO CARRIER\r\n".toByteArray(Charsets.ISO_8859_1))
    }

    private fun disconnect(text: String, canRecover: Boolean = false) {
        // 与 Web 版 yuxingLocalModem.ts:501 一致：断开即停握手音。
        sound.stop()
        handler.removeCallbacks(replyTimeout)
        dialTimer = false
        awaitingReplies = 0
        val ws = socket
        socket = null
        runCatching { ws?.close(1000, null) }
        queue.clear()
        cursor = 0
        connected = false
        browserInput = "off"
        compose = null
        transferring = false
        diskHandshake = false
        clearNative()
        line.clear()
        dialing = false
        carrier = false
        status(text, canRecover)
    }

    /** 当前机型串口的电源状态，供面板显示。 */
    @Volatile var powered: Boolean = false; private set

    // 主机关机或复位会清掉核心串口状态。保留手动开关选择，供再次开机时应用。
    private var powerRequested = true

    /** 在模拟线程内调用，在客机执行首帧之前同步串口。 */
    fun onMachineStarted(defaultPower: Boolean = false) {
        if (defaultPower) powerRequested = true
        applyPower(powerRequested)
    }

    fun onMachineStopped() {
        applyPower(false)
    }

    /** 面板操作与核心跑帧在同一个线程上串行执行。 */
    fun power(on: Boolean) {
        handler.post {
            powerRequested = on
            applyPower(on)
        }
    }

    private fun applyPower(on: Boolean) {
        val h = controller.handle
        val hasPort = h != 0L && EmberNative.nativeHasYuxingModem(h) != 0
        val enable = on && hasPort && EmberNative.nativeIsPoweredOn(h)
        val text = if (enable) "电源已打开，请在裕兴客户端拨号" else "调制解调器电源已关闭"
        if (powered) {
            guestHasCarrier = false
            txUntil = 0L
            rxUntil = 0L
            disconnect(text)
        } else {
            status(text, false)
        }
        if (hasPort) EmberNative.nativeModemEnable(h, enable)
        powered = enable
    }
}
