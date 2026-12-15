package com.ubvy.voice

object UbvyNative {
    init {
        System.loadLibrary("onnxruntime")
        System.loadLibrary("cactus")
        System.loadLibrary("ptts_ffi")
        System.loadLibrary("ubvy_core")
    }

    external fun nativeInit(
        modelsDir: String,
        quant: String,
        voiceName: String,
        threads: Int
    ): Boolean

    external fun nativeStartSession(systemPrompt: String): Boolean

    external fun nativePushMicPcm(pcm16k: ShortArray, count: Int)

    external fun nativePullSpeakerPcm(outPcm16k: ShortArray, maxCount: Int): Int

    external fun nativeSetVoice(voiceName: String): Boolean

    external fun nativeInterrupt()

    external fun nativeRequestBargeIn()

    external fun nativeSetAudioPolicy(halfDuplexSpeakerphone: Boolean, allowVoiceBargeIn: Boolean)

    external fun nativeSetSpeakerHwActive(playing: Boolean)

    external fun nativeGetTelemetryJson(): String

    external fun nativeShutdown()
}
