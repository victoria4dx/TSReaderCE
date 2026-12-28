package io.github.victoria4dx.tsremote.ui.pages

import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.ImageProxy
import androidx.camera.core.Preview
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.lifecycle.awaitInstance
import androidx.camera.view.PreviewView
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.ReaderException
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import io.github.victoria4dx.tsremote.R
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch

/** Shows the camera and reports the first QR code of a PC. The camera runs only while this is on the screen. */
@Composable
fun QrScanner(modifier: Modifier = Modifier, onFound: (String) -> Unit) {
    val context = LocalContext.current
    val owner = LocalLifecycleOwner.current
    val found by rememberUpdatedState(onFound)
    var failed by remember { mutableStateOf(false) }
    val view = remember { PreviewView(context) }
    LaunchedEffect(owner) {
        val executor = Executors.newSingleThreadExecutor()
        val done = AtomicBoolean(false)
        var provider: ProcessCameraProvider? = null
        try {
            provider = ProcessCameraProvider.awaitInstance(context)
            val preview = Preview.Builder().build().apply { surfaceProvider = view.surfaceProvider }
            val analysis = ImageAnalysis.Builder().setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST).build()
            val scope = this
            analysis.setAnalyzer(executor) { image ->
                val text = image.use { readQrCode(it) }
                // Other codes are passed on too: the page then says that it was not the right one
                if (text != null && done.compareAndSet(false, true)) scope.launch(Dispatchers.Main) { found(text) }
            }
            val camera = if (provider.hasCamera(CameraSelector.DEFAULT_BACK_CAMERA)) CameraSelector.DEFAULT_BACK_CAMERA else CameraSelector.DEFAULT_FRONT_CAMERA
            provider.unbindAll()
            provider.bindToLifecycle(owner, camera, preview, analysis)
            awaitCancellation()
        } catch (e: CancellationException) {
            throw e
        } catch (_: Exception) {
            // The camera library has several, some of them its own
            failed = true
        } finally {
            provider?.unbindAll()
            executor.shutdown()
        }
    }
    Box(modifier.padding(12.dp).clip(RoundedCornerShape(20.dp)), Alignment.Center) {
        AndroidView({ view }, Modifier.fillMaxSize())
        Canvas(Modifier.fillMaxSize()) {
            val side = size.minDimension * 0.65f
            drawRoundRect(Color.White, Offset((size.width - side) / 2, (size.height - side) / 2), Size(side, side), CornerRadius(24.dp.toPx()), Stroke(3.dp.toPx()))
        }
        Text(
            stringResource(if (failed) R.string.pair_camera_failed else R.string.pair_scan_hint),
            Modifier.align(Alignment.BottomCenter).padding(24.dp), color = Color.White, style = MaterialTheme.typography.titleMedium, textAlign = TextAlign.Center,
        )
    }
}

private val hints = mapOf(DecodeHintType.TRY_HARDER to true)

private fun readQrCode(image: ImageProxy): String? {
    val plane = image.planes[0]
    val buffer = plane.buffer
    val data = ByteArray(buffer.remaining())
    buffer.get(data)
    return decodeQrCode(data, plane.rowStride, image.width, image.height)
}

/** Looks for a QR code in the brightness of a picture. */
internal fun decodeQrCode(data: ByteArray, rowStride: Int, width: Int, height: Int): String? {
    if (width <= 0 || height <= 0 || data.size < rowStride.toLong() * (height - 1) + width) return null
    // The last line may be shorter than the others; the library wants all of them complete
    val complete = if (data.size >= rowStride * height) data else data.copyOf(rowStride * height)
    val source = PlanarYUVLuminanceSource(complete, rowStride, height, 0, 0, width, height, false)
    for (candidate in listOf(source, source.invert())) {
        try {
            return QRCodeReader().decode(BinaryBitmap(HybridBinarizer(candidate)), hints).text
        } catch (_: ReaderException) {
            // Not in this one
        }
    }
    return null
}
