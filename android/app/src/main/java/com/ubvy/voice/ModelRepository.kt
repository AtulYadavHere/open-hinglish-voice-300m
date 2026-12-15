package com.ubvy.voice

import android.content.Context
import android.net.Uri
import androidx.documentfile.provider.DocumentFile
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.BufferedInputStream
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.zip.ZipInputStream

data class VoiceOption(
    val id: String,
    val displayName: String,
    val shortName: String
)

val CATALOG_VOICES = listOf(
    VoiceOption("female_neha", "Neha (Female)", "Neha"),
    VoiceOption("female_priya", "Priya (Female)", "Priya"),
    VoiceOption("male_siddharth", "Siddharth (Male)", "Siddharth"),
    VoiceOption("male_aditya", "Aditya (Male)", "Aditya"),
    VoiceOption("default", "Default", "Default")
)

data class ModelStatus(
    val modelsDirPath: String,
    val speechRecognitionReady: Boolean,
    val aiBrainReady: Boolean,
    val hindiVoiceReady: Boolean,
    val hasQ4k: Boolean,
    val hasQ8: Boolean
) {
    val allReady: Boolean
        get() = speechRecognitionReady && aiBrainReady && hindiVoiceReady
}

data class TransferProgress(
    val active: Boolean = false,
    val fraction: Float = 0f,
    val stageLabel: String = "",
    val detailLabel: String = "",
    val errorMessage: String? = null
)

private data class DownloadSpec(
    val url: String,
    val relativePath: String,
    val label: String,
    val approxBytes: Long
)

class ModelRepository(private val context: Context) {
    private val prefs = context.getSharedPreferences("ubvy_voice_prefs", Context.MODE_PRIVATE)

    val internalModelsDir: File
        get() = File(context.filesDir, "models")

    fun ensureBundledConfigs() {
        val roots = listOfNotNull(context.filesDir, context.getExternalFilesDir(null))
        val names = listOf("runtime_guardrails.json", "telecaller.gbnf", "facts.json")
        for (root in roots) {
            val cfgDir = File(root, "config").apply { mkdirs() }
            for (name in names) {
                val dst = File(cfgDir, name)
                if (!dst.exists() || dst.length() == 0L) {
                    try {
                        context.assets.open("config/$name").use { inp ->
                            dst.outputStream().use { out -> inp.copyTo(out) }
                        }
                    } catch (_: Throwable) {
                    }
                }
            }
        }
    }

    fun getHfToken(): String = prefs.getString("hf_token", "") ?: ""

    fun saveHfToken(token: String) {
        prefs.edit().putString("hf_token", token.trim()).apply()
    }

    private fun resolveActiveModelsDir(): File {
        val intDir = internalModelsDir
        if (hasAnyModels(intDir)) return intDir
        val ext = context.getExternalFilesDir(null)
        if (ext != null) {
            val extModels = File(ext, "models")
            if (hasAnyModels(extModels) && extModels.canRead()) {
                return extModels
            }
        }
        return intDir
    }

    private fun hasAnyModels(dir: File): Boolean {
        val s = File(dir, "shruti").listFiles()?.any { it.isFile && it.name.endsWith(".cact") } == true
        val g = File(dir, "gemma").listFiles()?.any { it.isFile && it.name.endsWith(".gguf") } == true
        val p = File(dir, "phonon-40m-hi/config.json").isFile
        return s || g || p
    }

    fun inspect(): ModelStatus {
        val dir = resolveActiveModelsDir()
        val shrutiOk = File(dir, "shruti").listFiles()
            ?.any { it.isFile && it.name.endsWith(".cact") && it.length() > 1_000_000L } == true
        val gemmaOk = File(dir, "gemma").listFiles()
            ?.any { it.isFile && it.name.endsWith(".gguf") && it.length() > 5_000_000L } == true

        val phononDir = File(dir, "phonon-40m-hi")
        val hasQ4k = File(phononDir, "model.q4k.gguf").let { it.isFile && it.length() > 10_000_000L }
        val hasQ8 = File(phononDir, "model.q8.gguf").let { it.isFile && it.length() > 10_000_000L }
        val phononOk = File(phononDir, "config.json").isFile &&
            File(phononDir, "tokenizer.json").isFile &&
            File(phononDir, "default-voice.safetensors").isFile &&
            (hasQ4k || hasQ8)

        return ModelStatus(
            modelsDirPath = dir.absolutePath,
            speechRecognitionReady = shrutiOk,
            aiBrainReady = gemmaOk,
            hindiVoiceReady = phononOk,
            hasQ4k = hasQ4k,
            hasQ8 = hasQ8
        )
    }

    fun clearModels() {
        internalModelsDir.deleteRecursively()
        internalModelsDir.mkdirs()
    }

    private fun normalizeRelativeModelPath(rawPath: String): String? {
        val cleaned = rawPath.replace('\\', '/').trimStart('/')
        if (cleaned.contains("..")) return null
        val lower = cleaned.lowercase()
        val anchors = listOf("shruti/", "gemma/", "phonon-40m-hi/")
        for (a in anchors) {
            val idx = lower.indexOf(a)
            if (idx >= 0) {
                return cleaned.substring(idx)
            }
        }
        val baseName = cleaned.substringAfterLast('/')
        return when {
            baseName.endsWith(".cact") -> "shruti/$baseName"
            baseName.endsWith(".gguf") && baseName.startsWith("model.") -> "phonon-40m-hi/$baseName"
            baseName.endsWith(".gguf") -> "gemma/$baseName"
            baseName == "runtime_guardrails.json" || baseName == "telecaller.gbnf" || baseName == "facts.json" ->
                "gemma/$baseName"
            baseName == "config.json" || baseName == "tokenizer.json" || baseName == "default-voice.safetensors" ->
                "phonon-40m-hi/$baseName"
            baseName.endsWith(".safetensors") -> "phonon-40m-hi/voices/$baseName"
            else -> null
        }
    }

    suspend fun importFromZipUri(
        uri: Uri,
        onProgress: (TransferProgress) -> Unit
    ): Boolean = withContext(Dispatchers.IO) {
        try {
            ensureBundledConfigs()
            val targetRoot = internalModelsDir.apply { mkdirs() }
            val pickedName = DocumentFile.fromSingleUri(context, uri)?.name ?: ""
            if (pickedName.lowercase().endsWith(".gguf")) {
                val totalSize = context.contentResolver.openAssetFileDescriptor(uri, "r")?.use { it.length } ?: -1L
                val gemmaDir = File(targetRoot, "gemma").apply { mkdirs() }
                val outFile = File(gemmaDir, pickedName)
                val partFile = File(gemmaDir, "$pickedName.part")
                val buf = ByteArray(64 * 1024)
                var copied = 0L
                context.contentResolver.openInputStream(uri)?.use { inp ->
                    FileOutputStream(partFile).use { out ->
                        while (true) {
                            val r = inp.read(buf)
                            if (r <= 0) break
                            out.write(buf, 0, r)
                            copied += r
                            if (copied % (1024 * 1024) < buf.size) {
                                val frac = if (totalSize > 0) (copied.toFloat() / totalSize.toFloat()).coerceIn(0.05f, 0.96f) else 0.5f
                                onProgress(
                                    TransferProgress(
                                        active = true,
                                        fraction = frac,
                                        stageLabel = "Importing $pickedName",
                                        detailLabel = "${copied / (1024 * 1024)} MB copied"
                                    )
                                )
                            }
                        }
                    }
                } ?: throw IllegalStateException("Could not open selected GGUF file.")
                gemmaDir.listFiles()?.forEach { f ->
                    if (f.isFile && f.name.endsWith(".gguf") && f.name != pickedName) f.delete()
                }
                if (outFile.exists()) outFile.delete()
                partFile.renameTo(outFile)
                onProgress(TransferProgress(active = false, fraction = 1f, stageLabel = "Imported $pickedName"))
                return@withContext inspect().allReady
            }
            val totalSize = context.contentResolver.openAssetFileDescriptor(uri, "r")?.use { it.length } ?: -1L
            onProgress(TransferProgress(active = true, fraction = 0.05f, stageLabel = "Reading archive...", detailLabel = "Preparing models"))

            var copiedFiles = 0
            var approxExtracted = 0L
            val canonicalRoot = targetRoot.canonicalPath

            context.contentResolver.openInputStream(uri)?.use { rawIn ->
                ZipInputStream(BufferedInputStream(rawIn, 64 * 1024)).use { zis ->
                    val buf = ByteArray(64 * 1024)
                    while (true) {
                        val entry = zis.nextEntry ?: break
                        if (!entry.isDirectory) {
                            val rel = normalizeRelativeModelPath(entry.name)
                            if (rel != null) {
                                val outFile = File(targetRoot, rel)
                                if (!outFile.canonicalPath.startsWith(canonicalRoot + File.separator)) {
                                    throw SecurityException("Blocked invalid archive entry: ${entry.name}")
                                }
                                outFile.parentFile?.mkdirs()
                                val partFile = File(outFile.parentFile, outFile.name + ".part")
                                FileOutputStream(partFile).use { fos ->
                                    while (true) {
                                        val r = zis.read(buf)
                                        if (r <= 0) break
                                        fos.write(buf, 0, r)
                                        approxExtracted += r
                                        if (copiedFiles == 0 || approxExtracted % (1024 * 1024) < buf.size) {
                                            val frac = if (totalSize > 0) {
                                                (approxExtracted.toFloat() / (totalSize * 1.15f)).coerceIn(0.05f, 0.96f)
                                            } else {
                                                (0.1f + (copiedFiles * 0.06f)).coerceAtMost(0.95f)
                                            }
                                            onProgress(
                                                TransferProgress(
                                                    active = true,
                                                    fraction = frac,
                                                    stageLabel = "Importing ${outFile.name}",
                                                    detailLabel = "${approxExtracted / (1024 * 1024)} MB extracted"
                                                )
                                            )
                                        }
                                    }
                                }
                                if (outFile.exists()) outFile.delete()
                                partFile.renameTo(outFile)
                                copiedFiles++
                            }
                        }
                        zis.closeEntry()
                    }
                }
            } ?: throw IllegalStateException("Could not open selected archive.")

            val status = inspect()
            if (!status.allReady) {
                onProgress(
                    TransferProgress(
                        active = false,
                        fraction = 0f,
                        errorMessage = "Archive missing required model files (${copiedFiles} imported)."
                    )
                )
                return@withContext false
            }
            onProgress(TransferProgress(active = false, fraction = 1f, stageLabel = "Import complete"))
            true
        } catch (t: Throwable) {
            onProgress(
                TransferProgress(
                    active = false,
                    fraction = 0f,
                    errorMessage = t.message ?: "Failed to import ZIP archive."
                )
            )
            false
        }
    }

    suspend fun importFromTreeUri(
        treeUri: Uri,
        onProgress: (TransferProgress) -> Unit
    ): Boolean = withContext(Dispatchers.IO) {
        try {
            ensureBundledConfigs()
            val rootDoc = DocumentFile.fromTreeUri(context, treeUri)
                ?: throw IllegalStateException("Unable to read selected folder.")
            val files = mutableListOf<Pair<DocumentFile, String>>()

            fun collect(doc: DocumentFile, prefix: String) {
                for (child in doc.listFiles()) {
                    val name = child.name ?: continue
                    val rel = if (prefix.isEmpty()) name else "$prefix/$name"
                    if (child.isDirectory) {
                        collect(child, rel)
                    } else if (child.isFile) {
                        val norm = normalizeRelativeModelPath(rel)
                        if (norm != null) {
                            files += child to norm
                        }
                    }
                }
            }
            collect(rootDoc, "")

            if (files.isEmpty()) {
                onProgress(
                    TransferProgress(
                        active = false,
                        errorMessage = "No UBVY model files found in selected folder."
                    )
                )
                return@withContext false
            }

            val targetRoot = internalModelsDir.apply { mkdirs() }
            val buf = ByteArray(64 * 1024)
            files.forEachIndexed { idx, (doc, rel) ->
                val outFile = File(targetRoot, rel)
                outFile.parentFile?.mkdirs()
                val partFile = File(outFile.parentFile, outFile.name + ".part")
                onProgress(
                    TransferProgress(
                        active = true,
                        fraction = (idx.toFloat() / files.size.toFloat()).coerceIn(0.05f, 0.96f),
                        stageLabel = "Copying ${outFile.name}",
                        detailLabel = "${idx + 1} / ${files.size} files"
                    )
                )
                context.contentResolver.openInputStream(doc.uri)?.use { inp ->
                    FileOutputStream(partFile).use { out ->
                        while (true) {
                            val r = inp.read(buf)
                            if (r <= 0) break
                            out.write(buf, 0, r)
                        }
                    }
                }
                if (outFile.exists()) outFile.delete()
                partFile.renameTo(outFile)
            }

            val status = inspect()
            if (!status.allReady) {
                onProgress(
                    TransferProgress(
                        active = false,
                        errorMessage = "Folder imported, but some required model files are still missing."
                    )
                )
                return@withContext false
            }
            onProgress(TransferProgress(active = false, fraction = 1f, stageLabel = "Folder import complete"))
            true
        } catch (t: Throwable) {
            onProgress(
                TransferProgress(
                    active = false,
                    errorMessage = t.message ?: "Failed to import folder."
                )
            )
            false
        }
    }

    suspend fun downloadModels(
        quant: String,
        hfToken: String,
        onProgress: (TransferProgress) -> Unit
    ): Boolean = withContext(Dispatchers.IO) {
        try {
            ensureBundledConfigs()
            saveHfToken(hfToken)
            val token = hfToken.trim()
            val targetRoot = internalModelsDir.apply { mkdirs() }

            val wantQ8 = (quant == "q8")
            val specs = mutableListOf(
                DownloadSpec(
                    url = "https://huggingface.co/udgamlabs/Shruti/resolve/main/shruti.cact",
                    relativePath = "shruti/shruti.cact",
                    label = "Speech Recognition (Shruti, Apache-2.0)",
                    approxBytes = 29_600_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/unsloth/gemma-3-270m-it-GGUF/resolve/main/gemma-3-270m-it-Q4_0.gguf",
                    relativePath = "gemma/gemma-3-270m-it-Q4_0.gguf",
                    label = "AI Brain (Gemma-3 270M IT)",
                    approxBytes = 242_000_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/config.json",
                    relativePath = "phonon-40m-hi/config.json",
                    label = "Hindi Voice Config",
                    approxBytes = 5_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/tokenizer.json",
                    relativePath = "phonon-40m-hi/tokenizer.json",
                    label = "Hindi Voice Tokenizer",
                    approxBytes = 300_000L
                ),
                DownloadSpec(
                    url = if (wantQ8) {
                        "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/model.q8.gguf"
                    } else {
                        "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/model.q4k.gguf"
                    },
                    relativePath = if (wantQ8) "phonon-40m-hi/model.q8.gguf" else "phonon-40m-hi/model.q4k.gguf",
                    label = "Hindi Voice (${if (wantQ8) "Q8" else "Q4K"})",
                    approxBytes = if (wantQ8) 74_600_000L else 60_400_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/default-voice.safetensors",
                    relativePath = "phonon-40m-hi/default-voice.safetensors",
                    label = "Default Voice",
                    approxBytes = 260_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-voices/resolve/main/voices/SQgpIzX5a9SGAWKG.safetensors",
                    relativePath = "phonon-40m-hi/voices/female_neha.safetensors",
                    label = "Voice: Neha",
                    approxBytes = 260_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-voices/resolve/main/voices/jFWJL3QSYTW93PXP.safetensors",
                    relativePath = "phonon-40m-hi/voices/female_priya.safetensors",
                    label = "Voice: Priya",
                    approxBytes = 260_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-voices/resolve/main/voices/Rvx7upiOiOQ1q1mC.safetensors",
                    relativePath = "phonon-40m-hi/voices/male_siddharth.safetensors",
                    label = "Voice: Siddharth",
                    approxBytes = 260_000L
                ),
                DownloadSpec(
                    url = "https://huggingface.co/gradium/phonon-voices/resolve/main/voices/jVVCNYgum8HHwQ3e.safetensors",
                    relativePath = "phonon-40m-hi/voices/male_aditya.safetensors",
                    label = "Voice: Aditya",
                    approxBytes = 260_000L
                )
            )

            val totalApprox = specs.sumOf { it.approxBytes }.coerceAtLeast(1L)
            var doneApprox = 0L

            for (spec in specs) {
                val dst = File(targetRoot, spec.relativePath)
                dst.parentFile?.mkdirs()
                if (dst.isFile && dst.length() > (spec.approxBytes / 2).coerceAtLeast(100L)) {
                    doneApprox += spec.approxBytes
                    continue
                }
                val part = File(dst.parentFile, dst.name + ".part")
                downloadFileWithResume(
                    urlStr = spec.url,
                    partFile = part,
                    token = token,
                    onBytes = { fileDone, fileTotal ->
                        val cur = doneApprox + fileDone
                        val frac = (cur.toFloat() / totalApprox.toFloat()).coerceIn(0.02f, 0.99f)
                        val mbDone = fileDone / (1024 * 1024)
                        val mbTotal = if (fileTotal > 0) fileTotal / (1024 * 1024) else spec.approxBytes / (1024 * 1024)
                        onProgress(
                            TransferProgress(
                                active = true,
                                fraction = frac,
                                stageLabel = spec.label,
                                detailLabel = if (mbTotal > 0) "${mbDone} / ${mbTotal} MB" else "${fileDone / 1024} KB"
                            )
                        )
                    }
                )
                if (dst.exists()) dst.delete()
                part.renameTo(dst)
                doneApprox += spec.approxBytes
            }

            val status = inspect()
            if (!status.allReady) {
                onProgress(
                    TransferProgress(
                        active = false,
                        errorMessage = "Download incomplete. Please retry on Wi-Fi."
                    )
                )
                return@withContext false
            }
            onProgress(TransferProgress(active = false, fraction = 1f, stageLabel = "All models ready"))
            true
        } catch (t: Throwable) {
            onProgress(
                TransferProgress(
                    active = false,
                    errorMessage = t.message ?: "Download failed."
                )
            )
            false
        }
    }

    suspend fun downloadGeneralBrain(
        hfToken: String,
        onProgress: (TransferProgress) -> Unit
    ): Boolean = withContext(Dispatchers.IO) {
        try {
            ensureBundledConfigs()
            saveHfToken(hfToken)
            val token = hfToken.trim()
            val gemmaDir = File(internalModelsDir, "gemma").apply { mkdirs() }
            val fileName = "gemma-3-270m-it-Q4_0.gguf"
            val dst = File(gemmaDir, fileName)
            val part = File(gemmaDir, "$fileName.part")
            val url = "https://huggingface.co/unsloth/gemma-3-270m-it-GGUF/resolve/main/$fileName"

            downloadFileWithResume(
                urlStr = url,
                partFile = part,
                token = token,
                onBytes = { fileDone, fileTotal ->
                    val approx = if (fileTotal > 0) fileTotal else 242_000_000L
                    val frac = (fileDone.toFloat() / approx.toFloat()).coerceIn(0.02f, 0.99f)
                    onProgress(
                        TransferProgress(
                            active = true,
                            fraction = frac,
                            stageLabel = "Downloading General AI Brain (Gemma-3 270M IT)",
                            detailLabel = "${fileDone / (1024 * 1024)} / ${approx / (1024 * 1024)} MB"
                        )
                    )
                }
            )
            gemmaDir.listFiles()?.forEach { f ->
                if (f.isFile && f.name.endsWith(".gguf") && f.name != fileName) f.delete()
            }
            if (dst.exists()) dst.delete()
            part.renameTo(dst)
            onProgress(TransferProgress(active = false, fraction = 1f, stageLabel = "General AI Brain ready"))
            inspect().allReady
        } catch (t: Throwable) {
            onProgress(
                TransferProgress(
                    active = false,
                    errorMessage = t.message ?: "Download failed."
                )
            )
            false
        }
    }

    private fun downloadFileWithResume(
        urlStr: String,
        partFile: File,
        token: String,
        onBytes: (Long, Long) -> Unit
    ) {
        var existingBytes = if (partFile.exists()) partFile.length() else 0L
        var currentUrl = urlStr
        var redirects = 0
        var conn: HttpURLConnection

        while (true) {
            val url = URL(currentUrl)
            conn = (url.openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = false
                connectTimeout = 20_000
                readTimeout = 30_000
                if (token.isNotEmpty()) {
                    setRequestProperty("Authorization", "Bearer $token")
                }
                if (existingBytes > 0L) {
                    setRequestProperty("Range", "bytes=$existingBytes-")
                }
            }
            val code = conn.responseCode
            if (code in listOf(301, 302, 303, 307, 308)) {
                val loc = conn.getHeaderField("Location") ?: break
                conn.disconnect()
                currentUrl = URL(url, loc).toString()
                if (++redirects > 8) throw IllegalStateException("Too many redirects.")
                continue
            }
            break
        }

        val code = conn.responseCode
        if (code == 401 || code == 403) {
            conn.disconnect()
            throw IllegalStateException("Hugging Face access required (HTTP $code). Tap 'Accept Phonon License' and paste your HF token below.")
        }
        if (code == 416) {
            conn.disconnect()
            return
        }
        if (code !in 200..299) {
            conn.disconnect()
            throw IllegalStateException("HTTP $code downloading ${partFile.nameWithoutExtension}")
        }

        val append = (code == 206 && existingBytes > 0L)
        if (!append) existingBytes = 0L
        val contentLen = conn.contentLengthLong
        val totalBytes = if (contentLen > 0) existingBytes + contentLen else -1L

        val buf = ByteArray(64 * 1024)
        var downloaded = existingBytes
        var lastReport = 0L
        conn.inputStream.use { inp ->
            FileOutputStream(partFile, append).use { out ->
                while (true) {
                    val r = inp.read(buf)
                    if (r <= 0) break
                    out.write(buf, 0, r)
                    downloaded += r
                    if (downloaded - lastReport >= 128 * 1024 || downloaded == totalBytes) {
                        lastReport = downloaded
                        onBytes(downloaded, totalBytes)
                    }
                }
            }
        }
        conn.disconnect()
        onBytes(downloaded, totalBytes)
    }
}
