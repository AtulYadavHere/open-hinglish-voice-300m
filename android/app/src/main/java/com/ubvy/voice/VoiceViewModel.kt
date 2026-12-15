package com.ubvy.voice

import android.app.Application
import android.net.Uri
import android.util.Log
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

data class VoiceUiState(
    val modelStatus: ModelStatus,
    val isLoadingModels: Boolean = false,
    val isNativeReady: Boolean = false,
    val sessionActive: Boolean = false,
    val engineState: String = "idle",
    val selectedVoice: VoiceOption = CATALOG_VOICES.first(),
    val selectedQuant: String = "q4k",
    val speakerOn: Boolean = true,
    val micMuted: Boolean = false,
    val holdToTalk: Boolean = false,
    val voiceBargeInHeadphonesOnly: Boolean = false,
    val showCaptions: Boolean = true,
    val showDevStats: Boolean = false,
    val systemPrompt: String = PERSONA_PRESETS[0].second,
    val lastUserCaption: String = "",
    val lastAiCaption: String = "",
    val sttMs: Double = 0.0,
    val llmMs: Double = 0.0,
    val ttsTtfaMs: Double = 0.0,
    val vmRssMb: Double = 0.0,
    val statusError: String? = null,
    val savedHfToken: String = "",
    val transferProgress: TransferProgress = TransferProgress()
)

class VoiceViewModel(app: Application) : AndroidViewModel(app) {
    private val repo = ModelRepository(app.applicationContext)
    val audioController = VoiceAudioController(app.applicationContext)

    val audioLevel: StateFlow<Float> = audioController.audioLevel

    private val _uiState = MutableStateFlow(
        VoiceUiState(
            modelStatus = run {
                repo.ensureBundledConfigs()
                repo.inspect()
            },
            savedHfToken = repo.getHfToken()
        )
    )
    val uiState: StateFlow<VoiceUiState> = _uiState.asStateFlow()

    init {
        if (_uiState.value.modelStatus.allReady) {
            loadNativeEngine()
        }
        startTelemetryLoop()
    }

    fun refreshModelStatusAndLoadIfReady() {
        val status = repo.inspect()
        _uiState.update { it.copy(modelStatus = status) }
        if (status.allReady && !_uiState.value.isNativeReady && !_uiState.value.isLoadingModels) {
            loadNativeEngine()
        }
    }

    fun loadNativeEngine(
        quant: String = _uiState.value.selectedQuant,
        voiceId: String = _uiState.value.selectedVoice.id
    ) {
        val status = repo.inspect()
        _uiState.update { it.copy(modelStatus = status) }
        if (!status.allReady) {
            _uiState.update { it.copy(isNativeReady = false, isLoadingModels = false) }
            return
        }

        viewModelScope.launch {
            _uiState.update { it.copy(isLoadingModels = true, statusError = null) }
            if (_uiState.value.sessionActive) {
                audioController.stop()
                _uiState.update { it.copy(sessionActive = false, engineState = "idle") }
            }

            var errStr: String? = null
            val ok = withContext(Dispatchers.IO) {
                try {
                    UbvyNative.nativeInit(status.modelsDirPath, quant, voiceId, 2)
                } catch (t: Throwable) {
                    Log.e("UbvyVoice", "nativeInit threw", t)
                    errStr = t.message ?: t.javaClass.simpleName
                    false
                }
            }

            if (!ok && errStr == null) {
                val tel = withContext(Dispatchers.IO) {
                    runCatching { JSONObject(UbvyNative.nativeGetTelemetryJson()) }.getOrNull()
                }
                errStr = tel?.optString("error")?.takeIf { it.isNotEmpty() } ?: "Could not initialize voice engine."
            }

            _uiState.update {
                it.copy(
                    isLoadingModels = false,
                    isNativeReady = ok,
                    statusError = if (ok) null else errStr
                )
            }
        }
    }

    fun toggleSession() {
        val cur = _uiState.value
        if (!cur.isNativeReady || cur.isLoadingModels) return

        if (cur.sessionActive) {
            audioController.setHalfDuplexGate(false)
            audioController.flushPlayback()
            audioController.stop()
            viewModelScope.launch(Dispatchers.IO) { runCatching { UbvyNative.nativeInterrupt() } }
            _uiState.update { it.copy(sessionActive = false, micMuted = false, engineState = "idle") }
            return
        }

        viewModelScope.launch {
            val started = withContext(Dispatchers.IO) {
                runCatching { UbvyNative.nativeStartSession(cur.systemPrompt) }.getOrDefault(false)
            }
            if (started) {
                val halfDuplex = cur.speakerOn || !cur.voiceBargeInHeadphonesOnly
                val allowBarge = !cur.speakerOn && cur.voiceBargeInHeadphonesOnly
                withContext(Dispatchers.IO) {
                    runCatching { UbvyNative.nativeSetAudioPolicy(halfDuplex, allowBarge) }
                }
                audioController.setSpeakerphone(cur.speakerOn)
                audioController.setHoldToTalkMode(cur.holdToTalk)
                audioController.setHalfDuplexGate(false)
                audioController.setMicMuted(false)
                audioController.start()
                _uiState.update { it.copy(sessionActive = true, micMuted = false, engineState = "listening", statusError = null) }
            } else {
                _uiState.update { it.copy(statusError = "Unable to start voice session.") }
            }
        }
    }

    fun interruptOrToggleSession() {
        val cur = _uiState.value
        if (cur.sessionActive && (cur.engineState == "speaking" || cur.engineState == "thinking" || cur.engineState == "cooldown")) {
            audioController.setHalfDuplexGate(true)
            audioController.flushPlayback()
            viewModelScope.launch(Dispatchers.IO) {
                runCatching { UbvyNative.nativeInterrupt() }
            }
        } else {
            toggleSession()
        }
    }

    private fun syncAudioPolicy(speakerOn: Boolean, voiceBargeIn: Boolean) {
        val halfDuplex = speakerOn || !voiceBargeIn
        val allowBarge = !speakerOn && voiceBargeIn
        viewModelScope.launch(Dispatchers.IO) {
            runCatching { UbvyNative.nativeSetAudioPolicy(halfDuplex, allowBarge) }
        }
    }

    fun toggleSpeaker() {
        val next = !_uiState.value.speakerOn
        audioController.setSpeakerphone(next)
        _uiState.update { it.copy(speakerOn = next) }
        syncAudioPolicy(next, _uiState.value.voiceBargeInHeadphonesOnly)
    }

    fun setVoiceBargeInHeadphonesOnly(enabled: Boolean) {
        _uiState.update { it.copy(voiceBargeInHeadphonesOnly = enabled) }
        syncAudioPolicy(_uiState.value.speakerOn, enabled)
    }

    fun toggleMicMute() {
        val next = !_uiState.value.micMuted
        audioController.setMicMuted(next)
        _uiState.update { it.copy(micMuted = next) }
    }

    fun setHoldToTalk(enabled: Boolean) {
        audioController.setHoldToTalkMode(enabled)
        _uiState.update { it.copy(holdToTalk = enabled) }
    }

    fun setPushToTalkPressed(pressed: Boolean) {
        audioController.setPushToTalkPressed(pressed)
    }

    fun selectVoice(option: VoiceOption) {
        _uiState.update { it.copy(selectedVoice = option) }
        if (_uiState.value.isNativeReady) {
            viewModelScope.launch(Dispatchers.IO) {
                runCatching { UbvyNative.nativeSetVoice(option.id) }
            }
        }
    }

    fun setQuant(quant: String) {
        if (quant == _uiState.value.selectedQuant) return
        _uiState.update { it.copy(selectedQuant = quant) }
        if (!_uiState.value.isLoadingModels && _uiState.value.modelStatus.allReady) {
            loadNativeEngine(quant = quant, voiceId = _uiState.value.selectedVoice.id)
        }
    }

    fun setSystemPrompt(prompt: String) {
        _uiState.update { it.copy(systemPrompt = prompt) }
    }

    fun setShowCaptions(show: Boolean) {
        _uiState.update { it.copy(showCaptions = show) }
    }

    fun setShowDevStats(show: Boolean) {
        _uiState.update { it.copy(showDevStats = show) }
    }

    fun saveHfToken(token: String) {
        repo.saveHfToken(token)
        _uiState.update { it.copy(savedHfToken = token.trim()) }
    }

    fun importModelsZip(uri: Uri) {
        viewModelScope.launch {
            val ok = repo.importFromZipUri(uri) { p ->
                _uiState.update { it.copy(transferProgress = p) }
            }
            val status = repo.inspect()
            _uiState.update { it.copy(modelStatus = status) }
            if (ok && status.allReady) {
                loadNativeEngine()
            }
        }
    }

    fun importModelsFolder(uri: Uri) {
        viewModelScope.launch {
            val ok = repo.importFromTreeUri(uri) { p ->
                _uiState.update { it.copy(transferProgress = p) }
            }
            val status = repo.inspect()
            _uiState.update { it.copy(modelStatus = status) }
            if (ok && status.allReady) {
                loadNativeEngine()
            }
        }
    }

    fun downloadModelsWifi(token: String) {
        viewModelScope.launch {
            val ok = repo.downloadModels(_uiState.value.selectedQuant, token) { p ->
                _uiState.update { it.copy(transferProgress = p) }
            }
            val status = repo.inspect()
            _uiState.update { it.copy(modelStatus = status, savedHfToken = token.trim()) }
            if (ok && status.allReady) {
                loadNativeEngine()
            }
        }
    }

    fun downloadGeneralBrainWifi(token: String) {
        viewModelScope.launch {
            if (_uiState.value.sessionActive) {
                audioController.stop()
                _uiState.update { it.copy(sessionActive = false, micMuted = false, engineState = "idle") }
            }
            val ok = repo.downloadGeneralBrain(token) { p ->
                _uiState.update { it.copy(transferProgress = p) }
            }
            val status = repo.inspect()
            _uiState.update { it.copy(modelStatus = status, savedHfToken = token.trim()) }
            if (ok && status.allReady) {
                loadNativeEngine()
            }
        }
    }

    fun clearInstalledModels() {
        viewModelScope.launch {
            if (_uiState.value.sessionActive) {
                audioController.stop()
            }
            withContext(Dispatchers.IO) {
                runCatching { UbvyNative.nativeShutdown() }
                repo.clearModels()
            }
            _uiState.update {
                it.copy(
                    modelStatus = repo.inspect(),
                    isNativeReady = false,
                    sessionActive = false,
                    engineState = "idle",
                    lastUserCaption = "",
                    lastAiCaption = "",
                    transferProgress = TransferProgress()
                )
            }
        }
    }

    private fun startTelemetryLoop() {
        viewModelScope.launch {
            while (true) {
                delay(if (_uiState.value.sessionActive) 120 else 250)
                if (!_uiState.value.isNativeReady && !_uiState.value.showDevStats) continue
                val jsonStr = runCatching {
                    withContext(Dispatchers.IO) { UbvyNative.nativeGetTelemetryJson() }
                }.getOrNull() ?: continue
                runCatching {
                    val obj = JSONObject(jsonStr)
                    _uiState.update { cur ->
                        val u = obj.optString("last_user_text", "")
                        val a = obj.optString("last_ai_text", "")
                        val nextState = if (cur.sessionActive) obj.optString("state", "listening") else "idle"
                        val halfDuplexActive = cur.speakerOn || !cur.voiceBargeInHeadphonesOnly
                        val gateMic = cur.sessionActive && halfDuplexActive && nextState != "listening"
                        audioController.setHalfDuplexGate(gateMic)
                        cur.copy(
                            sttMs = obj.optDouble("stt_ms", cur.sttMs),
                            llmMs = obj.optDouble("llm_first_tok_ms", cur.llmMs),
                            ttsTtfaMs = obj.optDouble("tts_ttfa_ms", cur.ttsTtfaMs),
                            vmRssMb = obj.optDouble("vm_rss_mb", cur.vmRssMb),
                            engineState = nextState,
                            lastUserCaption = if (u.isNotEmpty()) u else cur.lastUserCaption,
                            lastAiCaption = if (a.isNotEmpty()) a else cur.lastAiCaption
                        )
                    }
                }
            }
        }
    }

    override fun onCleared() {
        super.onCleared()
        audioController.stop()
        runCatching { UbvyNative.nativeShutdown() }
    }
}
