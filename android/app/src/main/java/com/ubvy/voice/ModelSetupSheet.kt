package com.ubvy.voice

import android.content.Intent
import android.net.Uri
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.CheckCircle
import androidx.compose.material.icons.rounded.CloudDownload
import androidx.compose.material.icons.rounded.DeleteOutline
import androidx.compose.material.icons.rounded.FolderOpen
import androidx.compose.material.icons.rounded.Key
import androidx.compose.material.icons.rounded.OpenInBrowser
import androidx.compose.material.icons.rounded.RadioButtonUnchecked
import androidx.compose.material.icons.rounded.Visibility
import androidx.compose.material.icons.rounded.VisibilityOff
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

@Composable
fun ModelSetupContent(
    modelStatus: ModelStatus,
    transferProgress: TransferProgress,
    savedHfToken: String,
    selectedQuant: String,
    onImportZipClick: () -> Unit,
    onImportFolderClick: () -> Unit,
    onDownloadWifiClick: (String) -> Unit,
    onDownloadGeneralBrainClick: (String) -> Unit = {},
    onSaveHfToken: (String) -> Unit,
    onClearModelsClick: () -> Unit,
    showClearButton: Boolean = false,
    modifier: Modifier = Modifier
) {
    val context = LocalContext.current
    var hfTokenInput by remember(savedHfToken) { mutableStateOf(savedHfToken) }
    var showToken by remember { mutableStateOf(false) }

    Column(
        modifier = modifier
            .fillMaxWidth()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Text(
            text = "Offline Voice Setup",
            fontSize = 20.sp,
            fontWeight = FontWeight.Bold,
            color = Color(0xFFF3F4F6)
        )
        Text(
            text = "Install the 3 on-device AI components once (~175 MB) to run completely offline Speech-to-Speech.",
            fontSize = 13.sp,
            color = Color(0xFF9CA3AF)
        )

        // 3 clean component rows
        Surface(
            shape = RoundedCornerShape(16.dp),
            color = Color(0xFF131A26),
            border = BorderStroke(1.dp, Color(0xFF263042)),
            modifier = Modifier.fillMaxWidth()
        ) {
            Column(
                modifier = Modifier.padding(14.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                SetupRow(
                    title = "Speech Recognition",
                    subtitle = "Shruti 55M • Hindi & Hinglish",
                    ready = modelStatus.speechRecognitionReady
                )
                SetupRow(
                    title = "AI Brain",
                    subtitle = "Gemma-3 116M • On-device reasoning",
                    ready = modelStatus.aiBrainReady
                )
                SetupRow(
                    title = "Hindi Voice",
                    subtitle = "Phonon 40M (${selectedQuant.uppercase()}) • 5 voices",
                    ready = modelStatus.hindiVoiceReady
                )
            }
        }

        if (transferProgress.active || transferProgress.errorMessage != null) {
            Surface(
                shape = RoundedCornerShape(14.dp),
                color = Color(0xFF131A26),
                border = BorderStroke(
                    1.dp,
                    if (transferProgress.errorMessage != null) Color(0xFFEF4444) else Color(0xFF3B82F6)
                ),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    if (transferProgress.active) {
                        Text(
                            text = transferProgress.stageLabel.ifEmpty { "Working..." },
                            color = Color(0xFFF3F4F6),
                            fontSize = 13.sp,
                            fontWeight = FontWeight.Medium
                        )
                        LinearProgressIndicator(
                            progress = { transferProgress.fraction.coerceIn(0f, 1f) },
                            modifier = Modifier.fillMaxWidth().height(6.dp)
                        )
                        if (transferProgress.detailLabel.isNotEmpty()) {
                            Text(
                                text = transferProgress.detailLabel,
                                color = Color(0xFF9CA3AF),
                                fontSize = 11.sp
                            )
                        }
                    }
                    transferProgress.errorMessage?.let { err ->
                        Text(
                            text = err,
                            color = Color(0xFFFCA5A5),
                            fontSize = 12.sp
                        )
                    }
                }
            }
        }

        // Primary Import from Phone actions
        Button(
            onClick = onImportZipClick,
            enabled = !transferProgress.active,
            colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF2563EB)),
            shape = RoundedCornerShape(14.dp),
            modifier = Modifier.fillMaxWidth().height(50.dp)
        ) {
            Icon(Icons.Rounded.FolderOpen, contentDescription = null, modifier = Modifier.size(18.dp))
            Spacer(modifier = Modifier.width(8.dp))
            Text("Import Models or Custom .gguf (.zip / .gguf)", fontWeight = FontWeight.SemiBold)
        }

        OutlinedButton(
            onClick = onImportFolderClick,
            enabled = !transferProgress.active,
            shape = RoundedCornerShape(14.dp),
            border = BorderStroke(1.dp, Color(0xFF334155)),
            modifier = Modifier.fillMaxWidth().height(46.dp)
        ) {
            Icon(Icons.Rounded.FolderOpen, contentDescription = null, modifier = Modifier.size(18.dp), tint = Color(0xFF93C5FD))
            Spacer(modifier = Modifier.width(8.dp))
            Text("Or Choose Downloads Folder", color = Color(0xFFE5E7EB))
        }

        // Download on Wi-Fi + Hugging Face Access card
        Surface(
            shape = RoundedCornerShape(16.dp),
            color = Color(0xFF131A26),
            border = BorderStroke(1.dp, Color(0xFF263042)),
            modifier = Modifier.fillMaxWidth()
        ) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(
                    text = "Hugging Face Access (for Wi-Fi Download)",
                    color = Color(0xFFF3F4F6),
                    fontSize = 14.sp,
                    fontWeight = FontWeight.SemiBold
                )
                Text(
                    text = "Accept the Phonon voice terms once on Hugging Face, then enter your HF token.",
                    color = Color(0xFF9CA3AF),
                    fontSize = 12.sp
                )
                OutlinedButton(
                    onClick = {
                        val intent = Intent(Intent.ACTION_VIEW, Uri.parse("https://huggingface.co/gradium/phonon-40m-hi"))
                        context.startActivity(intent)
                    },
                    shape = RoundedCornerShape(12.dp),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Icon(Icons.Rounded.OpenInBrowser, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(modifier = Modifier.width(6.dp))
                    Text("Accept Phonon License in Browser", fontSize = 12.sp)
                }

                OutlinedTextField(
                    value = hfTokenInput,
                    onValueChange = {
                        hfTokenInput = it
                        onSaveHfToken(it)
                    },
                    label = { Text("Hugging Face Token (hf_...)", fontSize = 12.sp) },
                    singleLine = true,
                    leadingIcon = { Icon(Icons.Rounded.Key, contentDescription = null, modifier = Modifier.size(18.dp)) },
                    trailingIcon = {
                        IconButton(onClick = { showToken = !showToken }) {
                            Icon(
                                if (showToken) Icons.Rounded.VisibilityOff else Icons.Rounded.Visibility,
                                contentDescription = "Toggle token visibility"
                            )
                        }
                    },
                    visualTransformation = if (showToken) VisualTransformation.None else PasswordVisualTransformation(),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedTextColor = Color(0xFFF3F4F6),
                        unfocusedTextColor = Color(0xFFF3F4F6),
                        focusedBorderColor = Color(0xFF3B82F6),
                        unfocusedBorderColor = Color(0xFF334155)
                    ),
                    modifier = Modifier.fillMaxWidth()
                )

                Button(
                    onClick = { onDownloadWifiClick(hfTokenInput) },
                    enabled = !transferProgress.active,
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF0D9488)),
                    shape = RoundedCornerShape(14.dp),
                    modifier = Modifier.fillMaxWidth().height(48.dp)
                ) {
                    Icon(Icons.Rounded.CloudDownload, contentDescription = null, modifier = Modifier.size(18.dp))
                    Spacer(modifier = Modifier.width(8.dp))
                    Text("Download on Wi-Fi", fontWeight = FontWeight.SemiBold)
                }

                OutlinedButton(
                    onClick = { onDownloadGeneralBrainClick(hfTokenInput) },
                    enabled = !transferProgress.active,
                    shape = RoundedCornerShape(14.dp),
                    border = BorderStroke(1.dp, Color(0xFF3B82F6)),
                    modifier = Modifier.fillMaxWidth().height(46.dp)
                ) {
                    Icon(Icons.Rounded.CloudDownload, contentDescription = null, modifier = Modifier.size(16.dp), tint = Color(0xFF93C5FD))
                    Spacer(modifier = Modifier.width(6.dp))
                    Text("Switch AI Brain: General Hinglish (242 MB)", fontSize = 12.sp, color = Color(0xFFE5E7EB))
                }
            }
        }

        if (showClearButton) {
            TextButton(
                onClick = onClearModelsClick,
                enabled = !transferProgress.active,
                modifier = Modifier.align(Alignment.CenterHorizontally)
            ) {
                Icon(Icons.Rounded.DeleteOutline, contentDescription = null, tint = Color(0xFFF87171), modifier = Modifier.size(16.dp))
                Spacer(modifier = Modifier.width(6.dp))
                Text("Clear Installed Models", color = Color(0xFFF87171), fontSize = 12.sp)
            }
        }

        Spacer(modifier = Modifier.height(12.dp))
    }
}

@Composable
private fun SetupRow(
    title: String,
    subtitle: String,
    ready: Boolean
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Icon(
            imageVector = if (ready) Icons.Rounded.CheckCircle else Icons.Rounded.RadioButtonUnchecked,
            contentDescription = null,
            tint = if (ready) Color(0xFF10B981) else Color(0xFF6B7280),
            modifier = Modifier.size(22.dp)
        )
        Spacer(modifier = Modifier.width(12.dp))
        Column(modifier = Modifier.weight(1f)) {
            Text(text = title, color = Color(0xFFF3F4F6), fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
            Text(text = subtitle, color = Color(0xFF9CA3AF), fontSize = 12.sp)
        }
        Text(
            text = if (ready) "Ready" else "Needed",
            color = if (ready) Color(0xFF10B981) else Color(0xFFF59E0B),
            fontSize = 12.sp,
            fontWeight = FontWeight.Medium
        )
    }
}
