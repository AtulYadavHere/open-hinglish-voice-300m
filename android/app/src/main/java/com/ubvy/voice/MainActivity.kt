package com.ubvy.voice

import android.Manifest
import android.content.pm.PackageManager
import android.os.Bundle
import android.view.MotionEvent
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.CallEnd
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.CloudDownload
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material.icons.rounded.Mic
import androidx.compose.material.icons.rounded.MicOff
import androidx.compose.material.icons.rounded.PhoneInTalk
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.Subtitles
import androidx.compose.material.icons.rounded.SubtitlesOff
import androidx.compose.material.icons.rounded.VolumeUp
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInteropFilter
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import androidx.core.view.WindowCompat
import androidx.lifecycle.viewmodel.compose.viewModel
import java.util.Locale

private val DarkBg = Color(0xFF0B0F17)
private val DarkCard = Color(0xFF131A26)
private val DarkElevated = Color(0xFF1C2638)

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContent {
            MaterialTheme(
                colorScheme = darkColorScheme(
                    background = DarkBg,
                    surface = DarkCard,
                    onBackground = Color(0xFFF3F4F6),
                    onSurface = Color(0xFFF3F4F6)
                )
            ) {
                UbvyConsumerVoiceApp()
            }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class, ExperimentalComposeUiApi::class)
@Composable
private fun UbvyConsumerVoiceApp(vm: VoiceViewModel = viewModel()) {
    val context = androidx.compose.ui.platform.LocalContext.current
    val state by vm.uiState.collectAsState()
    val audioLevel by vm.audioLevel.collectAsState()

    var hasMicPermission by remember {
        mutableStateOf(
            ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) ==
                PackageManager.PERMISSION_GRANTED
        )
    }

    val micPermLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.RequestPermission()
    ) { granted ->
        hasMicPermission = granted
        if (granted && state.isNativeReady && !state.sessionActive) {
            vm.toggleSession()
        }
    }

    val zipPickerLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument()
    ) { uri ->
        if (uri != null) vm.importModelsZip(uri)
    }

    val folderPickerLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocumentTree()
    ) { uri ->
        if (uri != null) vm.importModelsFolder(uri)
    }

    var showVoiceSheet by remember { mutableStateOf(false) }
    var showSettingsSheet by remember { mutableStateOf(false) }
    var showModelSetupSheet by remember { mutableStateOf(false) }

    fun ensureMicAndStartOrInterrupt() {
        if (!state.modelStatus.allReady) {
            showModelSetupSheet = true
            return
        }
        if (!hasMicPermission) {
            micPermLauncher.launch(Manifest.permission.RECORD_AUDIO)
            return
        }
        vm.interruptOrToggleSession()
    }

    Scaffold(
        containerColor = DarkBg,
        contentWindowInsets = WindowInsets(0, 0, 0, 0)
    ) { innerPadding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .background(DarkBg)
                .padding(innerPadding)
                .statusBarsPadding()
                .navigationBarsPadding()
                .padding(horizontal = 18.dp, vertical = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            // 1. Minimal Top Bar
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Box(
                        modifier = Modifier
                            .size(8.dp)
                            .clip(CircleShape)
                            .background(
                                when {
                                    state.isLoadingModels -> Color(0xFFF59E0B)
                                    state.isNativeReady -> Color(0xFF10B981)
                                    else -> Color(0xFFEF4444)
                                }
                            )
                    )
                    Spacer(modifier = Modifier.width(8.dp))
                    Text(
                        text = "UBVY Voice",
                        fontSize = 18.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = Color(0xFFF3F4F6)
                    )
                }

                Row(verticalAlignment = Alignment.CenterVertically) {
                    Surface(
                        onClick = { showVoiceSheet = true },
                        shape = RoundedCornerShape(20.dp),
                        color = DarkElevated,
                        border = BorderStroke(1.dp, Color(0xFF2B374B))
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp)
                        ) {
                            Text(
                                text = state.selectedVoice.shortName,
                                fontSize = 13.sp,
                                color = Color(0xFFE5E7EB),
                                fontWeight = FontWeight.Medium
                            )
                            Spacer(modifier = Modifier.width(2.dp))
                            Icon(
                                Icons.Rounded.KeyboardArrowDown,
                                contentDescription = "Choose Voice",
                                tint = Color(0xFF9CA3AF),
                                modifier = Modifier.size(16.dp)
                            )
                        }
                    }

                    Spacer(modifier = Modifier.width(4.dp))

                    IconButton(onClick = { showSettingsSheet = true }) {
                        Icon(
                            Icons.Rounded.Settings,
                            contentDescription = "Settings",
                            tint = Color(0xFFD1D5DB)
                        )
                    }
                }
            }

            // Optional 1-line Developer Stats pill (OFF by default)
            AnimatedVisibility(visible = state.showDevStats) {
                Surface(
                    shape = RoundedCornerShape(16.dp),
                    color = DarkCard,
                    border = BorderStroke(1.dp, Color(0xFF263042)),
                    modifier = Modifier.padding(top = 8.dp)
                ) {
                    Text(
                        text = String.format(
                            Locale.US,
                            "STT %.0fms · LLM %.0fms · TTS %.0fms · %.0fMB",
                            state.sttMs,
                            state.llmMs,
                            state.ttsTtfaMs,
                            state.vmRssMb
                        ),
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                        color = Color(0xFF34D399),
                        modifier = Modifier.padding(horizontal = 12.dp, vertical = 5.dp)
                    )
                }
            }

            state.statusError?.let { err ->
                Spacer(modifier = Modifier.height(6.dp))
                Text(
                    text = err,
                    color = Color(0xFFFCA5A5),
                    fontSize = 12.sp,
                    maxLines = 2,
                    textAlign = TextAlign.Center
                )
            }

            // 2. Center Stage (Voice-to-Voice Orb OR clean Model Setup Screen)
            if (!state.modelStatus.allReady) {
                Spacer(modifier = Modifier.height(14.dp))
                ModelSetupContent(
                    modelStatus = state.modelStatus,
                    transferProgress = state.transferProgress,
                    savedHfToken = state.savedHfToken,
                    selectedQuant = state.selectedQuant,
                    onImportZipClick = {
                        zipPickerLauncher.launch(arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream", "*/*"))
                    },
                    onImportFolderClick = { folderPickerLauncher.launch(null) },
                    onDownloadWifiClick = { tok -> vm.downloadModelsWifi(tok) },
                    onDownloadGeneralBrainClick = { tok -> vm.downloadGeneralBrainWifi(tok) },
                    onSaveHfToken = { tok -> vm.saveHfToken(tok) },
                    onClearModelsClick = { vm.clearInstalledModels() },
                    modifier = Modifier.weight(1f)
                )
            } else {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f),
                    contentAlignment = Alignment.Center
                ) {
                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.Center,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        VoiceOrbCanvas(
                            engineState = state.engineState,
                            sessionActive = state.sessionActive,
                            isLoadingModels = state.isLoadingModels,
                            isReady = state.isNativeReady,
                            audioLevel = audioLevel,
                            onTapOrb = { ensureMicAndStartOrInterrupt() }
                        )

                        Spacer(modifier = Modifier.height(22.dp))

                        // Live Floating Subtitles (2-3 clean lines)
                        AnimatedVisibility(
                            visible = state.showCaptions &&
                                (state.lastUserCaption.isNotEmpty() || state.lastAiCaption.isNotEmpty()),
                            enter = fadeIn(),
                            exit = fadeOut()
                        ) {
                            Column(
                                horizontalAlignment = Alignment.CenterHorizontally,
                                verticalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .padding(horizontal = 12.dp)
                            ) {
                                if (state.lastUserCaption.isNotEmpty()) {
                                    Text(
                                        text = state.lastUserCaption,
                                        color = Color(0xFF9CA3AF),
                                        fontSize = 14.sp,
                                        maxLines = 2,
                                        overflow = TextOverflow.Ellipsis,
                                        textAlign = TextAlign.Center
                                    )
                                }
                                if (state.lastAiCaption.isNotEmpty()) {
                                    Text(
                                        text = state.lastAiCaption,
                                        color = Color(0xFFF9FAFB),
                                        fontSize = 17.sp,
                                        fontWeight = FontWeight.Medium,
                                        maxLines = 3,
                                        overflow = TextOverflow.Ellipsis,
                                        textAlign = TextAlign.Center
                                    )
                                }
                            }
                        }

                        // Subtle captions toggle
                        if (state.sessionActive) {
                            Spacer(modifier = Modifier.height(10.dp))
                            Surface(
                                onClick = { vm.setShowCaptions(!state.showCaptions) },
                                shape = RoundedCornerShape(16.dp),
                                color = Color.Transparent
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 4.dp)
                                ) {
                                    Icon(
                                        if (state.showCaptions) Icons.Rounded.Subtitles else Icons.Rounded.SubtitlesOff,
                                        contentDescription = null,
                                        tint = Color(0xFF6B7280),
                                        modifier = Modifier.size(14.dp)
                                    )
                                    Spacer(modifier = Modifier.width(4.dp))
                                    Text(
                                        text = if (state.showCaptions) "Captions On" else "Captions Hidden",
                                        fontSize = 11.sp,
                                        color = Color(0xFF6B7280)
                                    )
                                }
                            }
                        }
                    }
                }
            }

            // Push-to-Talk Touch Pad (only shown when PTT mode + session active)
            if (state.modelStatus.allReady && state.holdToTalk && state.sessionActive) {
                var pttHeld by remember { mutableStateOf(false) }
                Surface(
                    shape = RoundedCornerShape(28.dp),
                    color = if (pttHeld) Color(0xFF14B8A6) else DarkElevated,
                    border = BorderStroke(1.dp, Color(0xFF334155)),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(bottom = 12.dp)
                        .height(52.dp)
                        .pointerInteropFilter { ev ->
                            when (ev.action) {
                                MotionEvent.ACTION_DOWN -> {
                                    pttHeld = true
                                    vm.setPushToTalkPressed(true)
                                    true
                                }
                                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                                    pttHeld = false
                                    vm.setPushToTalkPressed(false)
                                    true
                                }
                                else -> false
                            }
                        }
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Text(
                            text = if (pttHeld) "Listening... Release to Send" else "Hold to Talk",
                            color = Color.White,
                            fontWeight = FontWeight.SemiBold,
                            fontSize = 15.sp
                        )
                    }
                }
            }

            // 3. Bottom Call-Style Control Dock
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(vertical = 8.dp),
                horizontalArrangement = Arrangement.SpaceEvenly,
                verticalAlignment = Alignment.CenterVertically
            ) {
                // Left: Speaker / Earpiece toggle
                Surface(
                    onClick = { vm.toggleSpeaker() },
                    shape = CircleShape,
                    color = if (state.speakerOn) Color(0xFF1E3A8A) else DarkElevated,
                    border = BorderStroke(1.dp, if (state.speakerOn) Color(0xFF3B82F6) else Color(0xFF2B374B)),
                    modifier = Modifier.size(56.dp)
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Icon(
                            imageVector = if (state.speakerOn) Icons.Rounded.VolumeUp else Icons.Rounded.PhoneInTalk,
                            contentDescription = if (state.speakerOn) "Speaker On" else "Earpiece",
                            tint = Color(0xFFF3F4F6),
                            modifier = Modifier.size(24.dp)
                        )
                    }
                }

                // Center (76dp): Primary Mic / Start Voice OR Stop
                val centerEnabled = state.modelStatus.allReady && state.isNativeReady && !state.isLoadingModels
                Surface(
                    onClick = {
                        if (!state.modelStatus.allReady) {
                            showModelSetupSheet = true
                        } else if (!hasMicPermission) {
                            micPermLauncher.launch(Manifest.permission.RECORD_AUDIO)
                        } else if (state.isNativeReady && !state.isLoadingModels) {
                            vm.toggleSession()
                        }
                    },
                    shape = CircleShape,
                    color = when {
                        !state.modelStatus.allReady -> Color(0xFF374151)
                        state.sessionActive -> Color(0xFFDC2626)
                        centerEnabled -> Color(0xFF2563EB)
                        else -> Color(0xFF1F2937)
                    },
                    modifier = Modifier.size(76.dp)
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        Icon(
                            imageVector = if (state.sessionActive) Icons.Rounded.CallEnd else Icons.Rounded.Mic,
                            contentDescription = if (state.sessionActive) "End Voice Session" else "Start Voice Chat",
                            tint = Color.White,
                            modifier = Modifier.size(32.dp)
                        )
                    }
                }

                // Right: Mute Mic (active session) / Setup Models (when idle or missing)
                if (state.sessionActive) {
                    Surface(
                        onClick = { vm.toggleMicMute() },
                        shape = CircleShape,
                        color = if (state.micMuted) Color(0xFF7F1D1D) else DarkElevated,
                        border = BorderStroke(1.dp, if (state.micMuted) Color(0xFFEF4444) else Color(0xFF2B374B)),
                        modifier = Modifier.size(56.dp)
                    ) {
                        Box(contentAlignment = Alignment.Center) {
                            Icon(
                                imageVector = if (state.micMuted) Icons.Rounded.MicOff else Icons.Rounded.Mic,
                                contentDescription = if (state.micMuted) "Unmute Mic" else "Mute Mic",
                                tint = Color(0xFFF3F4F6),
                                modifier = Modifier.size(24.dp)
                            )
                        }
                    }
                } else {
                    Surface(
                        onClick = { showModelSetupSheet = true },
                        shape = CircleShape,
                        color = DarkElevated,
                        border = BorderStroke(1.dp, Color(0xFF2B374B)),
                        modifier = Modifier.size(56.dp)
                    ) {
                        Box(contentAlignment = Alignment.Center) {
                            Icon(
                                imageVector = Icons.Rounded.CloudDownload,
                                contentDescription = "Setup Models",
                                tint = if (state.modelStatus.allReady) Color(0xFF10B981) else Color(0xFF60A5FA),
                                modifier = Modifier.size(24.dp)
                            )
                        }
                    }
                }
            }
        }
    }

    // Voice Picker Bottom Sheet
    if (showVoiceSheet) {
        ModalBottomSheet(
            onDismissRequest = { showVoiceSheet = false },
            sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true),
            containerColor = DarkCard
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 20.dp, vertical = 8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                Text(
                    text = "Select Hindi Voice",
                    fontSize = 18.sp,
                    fontWeight = FontWeight.Bold,
                    color = Color(0xFFF3F4F6)
                )
                CATALOG_VOICES.forEach { option ->
                    val selected = option.id == state.selectedVoice.id
                    Surface(
                        onClick = {
                            vm.selectVoice(option)
                            showVoiceSheet = false
                        },
                        shape = RoundedCornerShape(14.dp),
                        color = if (selected) Color(0xFF1E3A8A) else DarkElevated,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Row(
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 14.dp),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                text = option.displayName,
                                fontSize = 15.sp,
                                fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                color = Color(0xFFF3F4F6)
                            )
                            if (selected) {
                                Icon(Icons.Rounded.Check, contentDescription = null, tint = Color(0xFF60A5FA))
                            }
                        }
                    }
                }
                Spacer(modifier = Modifier.height(16.dp))
            }
        }
    }

    // Settings Bottom Sheet
    if (showSettingsSheet) {
        ModalBottomSheet(
            onDismissRequest = { showSettingsSheet = false },
            sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true),
            containerColor = DarkCard
        ) {
            SettingsSheetContent(
                holdToTalk = state.holdToTalk,
                voiceBargeInHeadphonesOnly = state.voiceBargeInHeadphonesOnly,
                selectedQuant = state.selectedQuant,
                systemPrompt = state.systemPrompt,
                showCaptions = state.showCaptions,
                showDevStats = state.showDevStats,
                onHoldToTalkChange = { vm.setHoldToTalk(it) },
                onVoiceBargeInChange = { vm.setVoiceBargeInHeadphonesOnly(it) },
                onQuantChange = { vm.setQuant(it) },
                onSystemPromptChange = { vm.setSystemPrompt(it) },
                onShowCaptionsChange = { vm.setShowCaptions(it) },
                onShowDevStatsChange = { vm.setShowDevStats(it) },
                onManageModelsClick = {
                    showSettingsSheet = false
                    showModelSetupSheet = true
                }
            )
        }
    }

    // Model Setup Bottom Sheet (Manage Models)
    if (showModelSetupSheet) {
        ModalBottomSheet(
            onDismissRequest = { showModelSetupSheet = false },
            sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true),
            containerColor = DarkBg
        ) {
            ModelSetupContent(
                modelStatus = state.modelStatus,
                transferProgress = state.transferProgress,
                savedHfToken = state.savedHfToken,
                selectedQuant = state.selectedQuant,
                onImportZipClick = {
                    zipPickerLauncher.launch(arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream", "*/*"))
                },
                onImportFolderClick = { folderPickerLauncher.launch(null) },
                onDownloadWifiClick = { tok -> vm.downloadModelsWifi(tok) },
                onDownloadGeneralBrainClick = { tok -> vm.downloadGeneralBrainWifi(tok) },
                onSaveHfToken = { tok -> vm.saveHfToken(tok) },
                onClearModelsClick = { vm.clearInstalledModels() },
                showClearButton = state.modelStatus.allReady || state.modelStatus.speechRecognitionReady || state.modelStatus.aiBrainReady,
                modifier = Modifier.padding(horizontal = 20.dp)
            )
        }
    }
}
