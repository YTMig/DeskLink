package com.desklink

import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Bundle
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import androidx.appcompat.app.AppCompatActivity
import kotlinx.coroutines.*
import java.io.DataInputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer

class MainActivity : AppCompatActivity(), SurfaceHolder.Callback {
    private lateinit var surfaceView: SurfaceView
    private var codec: MediaCodec? = null
    private var width = 0
    private var height = 0
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private var networkJob: Job? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        enterImmersiveMode()
        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        setContentView(surfaceView)
    }

    private fun enterImmersiveMode() {
        if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.apply {
                hide(WindowInsets.Type.statusBars() or WindowInsets.Type.navigationBars())
                systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility =
                android.view.View.SYSTEM_UI_FLAG_FULLSCREEN or
                android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
        }
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        networkJob = scope.launch { connectLoop(holder.surface) }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        networkJob?.cancel()
        releaseCodec()
    }

    private suspend fun connectLoop(surface: android.view.Surface) {
        while (currentCoroutineContext().isActive) {
            try {
                Socket().use { socket ->
                    socket.tcpNoDelay = true
                    socket.connect(InetSocketAddress("127.0.0.1", 8080), 3000)
                    DataInputStream(socket.getInputStream()).use { input ->
                        while (currentCoroutineContext().isActive) {
                            val length = input.readInt()
                            if (length <= 0 || length > 16 * 1024 * 1024) continue
                            val payload = ByteArray(length)
                            input.readFully(payload)
                            deliver(payload, surface)
                        }
                    }
                }
            } catch (_: Exception) {
                delay(1000)
            }
        }
    }

    private fun deliver(payload: ByteArray, surface: android.view.Surface) {
        val nalUnits = splitNalUnits(payload)
        val sps = nalUnits.firstOrNull { (it.firstOrNull()?.toInt()?.and(0x1F)) == 7 }
        val pps = nalUnits.firstOrNull { (it.firstOrNull()?.toInt()?.and(0x1F)) == 8 }

        if (sps != null && pps != null) {
            val dimensions = parseSpsDimensions(sps)
            if (dimensions != null && (codec == null || dimensions.first != width || dimensions.second != height)) {
                releaseCodec()
                width = dimensions.first
                height = dimensions.second
                val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height)
                format.setByteBuffer("csd-0", ByteBuffer.wrap(sps))
                format.setByteBuffer("csd-1", ByteBuffer.wrap(pps))
                format.setInteger(MediaFormat.KEY_PRIORITY, 0)
                format.setInteger(MediaFormat.KEY_OPERATING_RATE, Int.MAX_VALUE)
                format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 2 * 1024 * 1024)
                if (android.os.Build.VERSION.SDK_INT >= 30) {
                    format.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
                }
                try {
                    codec = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC).apply {
                        configure(format, surface, null, 0)
                        start()
                    }
                } catch (_: Exception) {
                    codec = null
                }
            }
        }

        val decoder = codec ?: return
        val index = decoder.dequeueInputBuffer(2000)
        if (index >= 0) {
            val input = decoder.getInputBuffer(index)
            if (input != null) {
                input.clear()
                input.put(payload)
                decoder.queueInputBuffer(index, 0, payload.size, System.nanoTime() / 1000, 0)
            }
        }

        while (true) {
            val info = MediaCodec.BufferInfo()
            val outputIndex = decoder.dequeueOutputBuffer(info, 0)
            if (outputIndex == MediaCodec.INFO_TRY_AGAIN_LATER) break
            if (outputIndex >= 0) decoder.releaseOutputBuffer(outputIndex, true)
        }
    }

    private fun splitNalUnits(payload: ByteArray): List<ByteArray> {
        val units = mutableListOf<ByteArray>()
        var start = -1
        var index = 0
        while (index + 3 < payload.size) {
            val startCodeSize = if (payload[index].toInt() == 0 && payload[index + 1].toInt() == 0 && payload[index + 2].toInt() == 1) 3
            else if (payload[index].toInt() == 0 && payload[index + 1].toInt() == 0 && payload[index + 2].toInt() == 0 && payload[index + 3].toInt() == 1) 4
            else 0
            if (startCodeSize > 0) {
                if (start >= 0) units.add(payload.copyOfRange(start, index))
                start = index + startCodeSize
                index += startCodeSize
            } else index++
        }
        if (start >= 0 && start < payload.size) units.add(payload.copyOfRange(start, payload.size))
        return units
    }

    private fun parseSpsDimensions(sps: ByteArray): Pair<Int, Int>? {
        if (sps.size < 4) return null
        val rbsp = removeEmulationPrevention(sps.copyOfRange(1, sps.size))
        val reader = BitReader(rbsp)

        reader.readBits(8)
        reader.readBits(8)
        reader.readBits(8)
        reader.readUnsignedGolomb()

        val chromaFormat = reader.readUnsignedGolomb()
        if (chromaFormat == 3) reader.readBit()
        reader.readUnsignedGolomb()
        reader.readUnsignedGolomb()
        reader.readUnsignedGolomb()
        if (reader.readBit() == 1) {
            repeat(8) { if (reader.readBit() == 1) reader.readUnsignedGolomb() }
            repeat(8) { if (reader.readBit() == 1) reader.readUnsignedGolomb() }
            repeat(8) { if (reader.readBit() == 1) reader.readUnsignedGolomb() }
            if (reader.readBit() == 1) repeat(4) { if (reader.readBit() == 1) reader.readUnsignedGolomb() }
        }
        reader.readUnsignedGolomb()
        val orderType = reader.readUnsignedGolomb()
        if (orderType == 0) reader.readUnsignedGolomb()
        else if (orderType == 1) {
            reader.readBit()
            reader.readSignedGolomb()
            reader.readSignedGolomb()
            repeat(reader.readUnsignedGolomb()) { reader.readSignedGolomb() }
        }
        reader.readUnsignedGolomb()
        reader.readBit()
        val mbWidth = reader.readUnsignedGolomb() + 1
        val mbHeight = reader.readUnsignedGolomb() + 1
        val frameOnly = reader.readBit()
        if (frameOnly == 0) reader.readBit()
        reader.readBit()

        var left = 0
        var right = 0
        var top = 0
        var bottom = 0
        if (reader.readBit() == 1) {
            left = reader.readUnsignedGolomb()
            right = reader.readUnsignedGolomb()
            top = reader.readUnsignedGolomb()
            bottom = reader.readUnsignedGolomb()
        }

        val cropUnitX = if (chromaFormat == 0) 1 else if (chromaFormat == 1) 2 else 2
        val cropUnitY = if (chromaFormat == 0) (2 - frameOnly) else (2 - frameOnly) * if (chromaFormat == 1) 2 else 2
        val width = mbWidth * 16 - cropUnitX * (left + right)
        val height = (2 - frameOnly) * mbHeight * 16 - cropUnitY * (top + bottom)
        return if (width > 0 && height > 0) width to height else null
    }

    private fun removeEmulationPrevention(input: ByteArray): ByteArray {
        val output = mutableListOf<Byte>()
        var i = 0
        while (i < input.size) {
            if (i + 2 < input.size && input[i].toInt() == 0 && input[i + 1].toInt() == 0 && input[i + 2].toInt() and 0xff == 3) {
                output.add(0); output.add(0); i += 3
            } else {
                output.add(input[i]); i++
            }
        }
        return output.toByteArray()
    }

    private fun releaseCodec() {
        codec?.let {
            try { it.stop() } catch (_: Exception) {}
            try { it.release() } catch (_: Exception) {}
        }
        codec = null
    }

    override fun onDestroy() {
        networkJob?.cancel()
        scope.cancel()
        releaseCodec()
        super.onDestroy()
    }

    private class BitReader(private val data: ByteArray) {
        private var position = 0

        fun readBit(): Int {
            if (position >= data.size * 8) return 0
            val value = (data[position / 8].toInt() shr (7 - position % 8)) and 1
            position++
            return value
        }

        fun readBits(count: Int): Int {
            var value = 0
            repeat(count) { value = (value shl 1) or readBit() }
            return value
        }

        fun readUnsignedGolomb(): Int {
            var zeros = 0
            while (readBit() == 0 && zeros < 32) zeros++
            if (zeros == 0) return 0
            return (1 shl zeros) - 1 + readBits(zeros)
        }

        fun readSignedGolomb(): Int {
            val code = readUnsignedGolomb()
            val sign = if (code and 1 == 1) 1 else -1
            return ((code + 1) / 2) * sign
        }
    }
}
