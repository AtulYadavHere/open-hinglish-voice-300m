package com.ubvy.voice

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

val PERSONA_PRESETS = listOf(
    "General Hinglish" to "मेरा नाम नेहा है और मैं एक मददगार हिंदी वॉइस असिस्टेंट हूँ। हमेशा सीधे, सरल और छोटे वाक्यों में जवाब दो।",
    "Local Shop Assistant" to "[FACTS: biz=Apna Kirana Demo | vertical=local shop billing and WhatsApp receipts | price_monthly_inr=999 per month | setup_inr=0 zero setup fee]",
    "Customer Support" to "[FACTS: biz=OpenVoice Helpdesk | vertical=offline voice assistant support | support_hours=10:00 to 19:00 IST]"
)

@Composable
fun SettingsSheetContent(
    holdToTalk: Boolean,
    voiceBargeInHeadphonesOnly: Boolean,
    selectedQuant: String,
    systemPrompt: String,
    showCaptions: Boolean,
    showDevStats: Boolean,
    onHoldToTalkChange: (Boolean) -> Unit,
    onVoiceBargeInChange: (Boolean) -> Unit,
    onQuantChange: (String) -> Unit,
    onSystemPromptChange: (String) -> Unit,
    onShowCaptionsChange: (Boolean) -> Unit,
    onShowDevStatsChange: (Boolean) -> Unit,
    onManageModelsClick: () -> Unit,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 20.dp, vertical = 8.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        Text(
            text = "Voice Settings",
            fontSize = 18.sp,
            fontWeight = FontWeight.Bold,
            color = Color(0xFFF3F4F6)
        )

        // Conversation Mode
        Text("Conversation Mode", color = Color(0xFF9CA3AF), fontSize = 12.sp, fontWeight = FontWeight.Medium)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            FilterChip(
                selected = !holdToTalk,
                onClick = { onHoldToTalkChange(false) },
                label = { Text("Hands-Free (Auto VAD)", fontSize = 12.sp) }
            )
            FilterChip(
                selected = holdToTalk,
                onClick = { onHoldToTalkChange(true) },
                label = { Text("Push-to-Talk", fontSize = 12.sp) }
            )
        }

        // Quality / RAM
        Text("Voice Quality & RAM", color = Color(0xFF9CA3AF), fontSize = 12.sp, fontWeight = FontWeight.Medium)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            FilterChip(
                selected = selectedQuant == "q4k",
                onClick = { onQuantChange("q4k") },
                label = { Text("Fast (Q4K)", fontSize = 12.sp) }
            )
            FilterChip(
                selected = selectedQuant == "q8",
                onClick = { onQuantChange("q8") },
                label = { Text("High Quality (Q8)", fontSize = 12.sp) }
            )
        }

        HorizontalDivider(color = Color(0xFF263042))

        // Assistant Persona / System Prompt
        Text("Assistant Persona", color = Color(0xFF9CA3AF), fontSize = 12.sp, fontWeight = FontWeight.Medium)
        Row(
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            modifier = Modifier.fillMaxWidth()
        ) {
            PERSONA_PRESETS.forEach { (label, promptText) ->
                FilterChip(
                    selected = systemPrompt == promptText,
                    onClick = { onSystemPromptChange(promptText) },
                    label = { Text(label, fontSize = 11.sp) }
                )
            }
        }

        OutlinedTextField(
            value = systemPrompt,
            onValueChange = onSystemPromptChange,
            label = { Text("System Prompt / Business Context", fontSize = 12.sp) },
            minLines = 3,
            maxLines = 5,
            colors = OutlinedTextFieldDefaults.colors(
                focusedTextColor = Color(0xFFF3F4F6),
                unfocusedTextColor = Color(0xFFF3F4F6),
                focusedBorderColor = Color(0xFF3B82F6),
                unfocusedBorderColor = Color(0xFF334155)
            ),
            modifier = Modifier.fillMaxWidth()
        )

        HorizontalDivider(color = Color(0xFF263042))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column(modifier = Modifier.weight(1f).padding(end = 12.dp)) {
                Text("Voice Barge-in (Headphones Only)", color = Color(0xFFF3F4F6), fontSize = 14.sp, fontWeight = FontWeight.Medium)
                Text("Off by default on speakerphone to block self-echo", color = Color(0xFF9CA3AF), fontSize = 12.sp)
            }
            Switch(checked = voiceBargeInHeadphonesOnly, onCheckedChange = onVoiceBargeInChange)
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column {
                Text("Live Captions", color = Color(0xFFF3F4F6), fontSize = 14.sp, fontWeight = FontWeight.Medium)
                Text("Show real-time speech subtitles", color = Color(0xFF9CA3AF), fontSize = 12.sp)
            }
            Switch(checked = showCaptions, onCheckedChange = onShowCaptionsChange)
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column {
                Text("Developer Stats", color = Color(0xFFF3F4F6), fontSize = 14.sp, fontWeight = FontWeight.Medium)
                Text("Show latency & RAM pill in top bar", color = Color(0xFF9CA3AF), fontSize = 12.sp)
            }
            Switch(checked = showDevStats, onCheckedChange = onShowDevStatsChange)
        }

        OutlinedButton(
            onClick = onManageModelsClick,
            shape = RoundedCornerShape(14.dp),
            modifier = Modifier.fillMaxWidth().height(46.dp)
        ) {
            Text("Manage Models (Import / Download / Clear)")
        }

        Spacer(modifier = Modifier.height(16.dp))
    }
}
