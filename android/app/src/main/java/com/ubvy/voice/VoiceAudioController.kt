package com.ubvy.voice

import android.annotation.SuppressLint
import android.content.Context
import android.media.AudioAttributes
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.AudioTrack
import android.media.MediaRecorder
import android.media.audiofx.AcousticEchoCanceler
import android.media.audiofx.NoiseSuppressor
import android.os.Build
import android.os.Process
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread
import kotlin.math.sqrt

class VoiceAudioController(context: Context) {
    companion object {
        const val SAMPLE_RATE_HZ = 16000
        const val FRAME_SAMPLES = 320 // 20 ms @ 16 kHz mono s16le
    }

    private val audioManager = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    private val running = AtomicBoolean(false)
    private val holdToTalkMode = AtomicBoolean(false)
    private val pttPressed = AtomicBoolean(false)
    private val pttJustReleased = AtomicBoolean(false)
    private val micMuted = AtomicBoolean(false)
    private val speakerOn = AtomicBoolean(true)
    private val halfDuplexGate = AtomicBoolean(false)

    private val _audioLevel = MutableStateFlow(0f)
    val audioLevel: StateFlow<Float> = _audioLevel.asStateFlow()

    @Volatile
    private var lastTxActiveMs: Long = 0L
    @Volatile
    private var activeTrack: AudioTrack? = null
    @Volatile
    private var writtenFrames: Long = 0L
    private val lifecycleLock = Any()

    private var rxThread: Thread? = null
    private var txThread: Thread? = null
    private var aec: AcousticEchoCanceler? = null
    private var ns: NoiseSuppressor? = null

    val isRunning: Boolean
        get() = running.get()

    fun setHoldToTalkMode(enabled: Boolean) {
        holdToTalkMode.set(enabled)
        if (!enabled) {
            pttPressed.set(false)
            pttJustReleased.set(false)
        }
    }

    fun setPushToTalkPressed(pressed: Boolean) {
        val prev = pttPressed.getAndSet(pressed)
        if (prev && !pressed) {
            pttJustReleased.set(true)
        }
    }

    fun setMicMuted(muted: Boolean) {
        micMuted.set(muted)
        if (muted) {
            _audioLevel.value = 0f
        }
    }

    fun setSpeakerphone(enabled: Boolean) {
        speakerOn.set(enabled)
        applyAudioRouting(enabled)
    }

    fun setHalfDuplexGate(blocked: Boolean) {
        halfDuplexGate.set(blocked)
    }

    fun flushPlayback() {
        val tr = activeTrack
        writtenFrames = 0L
        if (tr != null) {
            try {
                synchronized(lifecycleLock) {
                    if (activeTrack === tr && tr.state == AudioTrack.STATE_INITIALIZED) {
                        tr.pause()
                        tr.flush()
                        if (running.get()) {
                            tr.play()
                        }
                    }
                }
            } catch (_: Throwable) {
            }
        }
        runCatching { UbvyNative.nativeSetSpeakerHwActive(false) }
    }

    private fun computeNormalizedRms(buf: ShortArray, count: Int): Float {
        if (count <= 0) return 0f
        var sumSq = 0.0
        for (i in 0 until count) {
            val s = buf[i].toDouble() / 32768.0
            sumSq += s * s
        }
        val rms = sqrt(sumSq / count.toDouble()).toFloat()
        // Map typical voice RMS (~0.005..0.22) cleanly onto 0..1 for fluid orb animation
        return ((rms - 0.004f) * 5.2f).coerceIn(0f, 1f)
    }

    private fun applyAudioRouting(useSpeaker: Boolean) {
        try {
            audioManager.mode = AudioManager.MODE_IN_COMMUNICATION
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                val targetType = if (useSpeaker) {
                    AudioDeviceInfo.TYPE_BUILTIN_SPEAKER
                } else {
                    AudioDeviceInfo.TYPE_BUILTIN_EARPIECE
                }
                val device = audioManager.availableCommunicationDevices
                    .firstOrNull { it.type == targetType }
                if (device != null) {
                    audioManager.setCommunicationDevice(device)
                }
            } else {
                @Suppress("DEPRECATION")
                audioManager.isSpeakerphoneOn = useSpeaker
            }
        } catch (_: SecurityException) {
        } catch (_: Throwable) {
        }
    }

    @SuppressLint("MissingPermission")
    fun start() {
        if (!running.compareAndSet(false, true)) return
        applyAudioRouting(speakerOn.get())

        val minRecBytes = AudioRecord.getMinBufferSize(
            SAMPLE_RATE_HZ,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT
        ).coerceAtLeast(FRAME_SAMPLES * 2 * 8)

        val record = AudioRecord(
            MediaRecorder.AudioSource.VOICE_COMMUNICATION,
            SAMPLE_RATE_HZ,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT,
            minRecBytes
        )

        val sessionId = record.audioSessionId
        try {
            if (AcousticEchoCanceler.isAvailable()) {
                aec = AcousticEchoCanceler.create(sessionId)?.apply { enabled = true }
            }
        } catch (_: Throwable) {
        }
        try {
            if (NoiseSuppressor.isAvailable()) {
                ns = NoiseSuppressor.create(sessionId)?.apply { enabled = true }
            }
        } catch (_: Throwable) {
        }

        val minPlayBytes = AudioTrack.getMinBufferSize(
            SAMPLE_RATE_HZ,
            AudioFormat.CHANNEL_OUT_MONO,
            AudioFormat.ENCODING_PCM_16BIT
        ).coerceAtLeast(FRAME_SAMPLES * 2 * 8)

        val track = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                    .build()
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(SAMPLE_RATE_HZ)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                    .build()
            )
            .setBufferSizeInBytes(minPlayBytes)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .apply {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                }
            }
            .build()

        activeTrack = track
        writtenFrames = 0L
        record.startRecording()
        track.play()

        rxThread = thread(name = "ubvy-mic-rx", start = true) {
            Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO)
            val micBuf = ShortArray(FRAME_SAMPLES)
            val zeros = ShortArray(FRAME_SAMPLES)
            try {
                while (running.get()) {
                    val read = record.read(micBuf, 0, FRAME_SAMPLES)
                    if (read > 0) {
                        val muted = micMuted.get()
                        val gated = halfDuplexGate.get()
                        val allowSend = !muted && !gated && (!holdToTalkMode.get() || pttPressed.get())
                        if (allowSend) {
                            UbvyNative.nativePushMicPcm(micBuf, read)
                            if (System.currentTimeMillis() - lastTxActiveMs > 180L) {
                                val lvl = computeNormalizedRms(micBuf, read)
                                _audioLevel.value = _audioLevel.value * 0.45f + lvl * 0.55f
                            }
                        } else {
                            if (!muted && !gated && pttJustReleased.getAndSet(false)) {
                                repeat(30) {
                                    UbvyNative.nativePushMicPcm(zeros, FRAME_SAMPLES)
                                }
                            }
                            if (System.currentTimeMillis() - lastTxActiveMs > 180L) {
                                _audioLevel.value = _audioLevel.value * 0.8f
                            }
                        }
                    } else {
                        Thread.sleep(5)
                    }
                }
            } finally {
                _audioLevel.value = 0f
                try {
                    record.stop()
                } catch (_: Throwable) {
                }
                aec?.release()
                aec = null
                ns?.release()
                ns = null
                record.release()
            }
        }

        txThread = thread(name = "ubvy-spk-tx", start = true) {
            Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO)
            val spkBuf = ShortArray(FRAME_SAMPLES * 2)
            var hwActiveNotified = false
            try {
                while (running.get()) {
                    val got = UbvyNative.nativePullSpeakerPcm(spkBuf, spkBuf.size)
                    if (got > 0) {
                        lastTxActiveMs = System.currentTimeMillis()
                        if (!hwActiveNotified) {
                            hwActiveNotified = true
                            UbvyNative.nativeSetSpeakerHwActive(true)
                        }
                        val lvl = computeNormalizedRms(spkBuf, got)
                        _audioLevel.value = _audioLevel.value * 0.35f + lvl * 0.65f
                        val written = track.write(spkBuf, 0, got)
                        if (written > 0) {
                            writtenFrames += written.toLong()
                        }
                    } else {
                        if (hwActiveNotified) {
                            val head = try {
                                track.playbackHeadPosition.toLong() and 0xFFFFFFFFL
                            } catch (_: Throwable) {
                                writtenFrames
                            }
                            val elapsed = System.currentTimeMillis() - lastTxActiveMs
                            if (writtenFrames == 0L || head >= writtenFrames || elapsed > 220L) {
                                hwActiveNotified = false
                                writtenFrames = 0L
                                UbvyNative.nativeSetSpeakerHwActive(false)
                            }
                        }
                        Thread.sleep(10)
                    }
                }
            } finally {
                _audioLevel.value = 0f
                if (hwActiveNotified) {
                    runCatching { UbvyNative.nativeSetSpeakerHwActive(false) }
                }
                synchronized(lifecycleLock) {
                    activeTrack = null
                    writtenFrames = 0L
                    try {
                        track.stop()
                    } catch (_: Throwable) {
                    }
                    track.release()
                }
            }
        }
    }

    fun stop() {
        if (!running.compareAndSet(true, false)) return
        _audioLevel.value = 0f
        try {
            rxThread?.join(500)
        } catch (_: InterruptedException) {
        }
        try {
            txThread?.join(500)
        } catch (_: InterruptedException) {
        }
        rxThread = null
        txThread = null
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                audioManager.clearCommunicationDevice()
            } else {
                @Suppress("DEPRECATION")
                audioManager.isSpeakerphoneOn = false
            }
            audioManager.mode = AudioManager.MODE_NORMAL
        } catch (_: Throwable) {
        }
    }
}
