package io.github.victoria4dx.tsremote

import android.app.PendingIntent
import android.app.PictureInPictureParams
import android.app.RemoteAction
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.Rect
import android.graphics.drawable.Icon
import android.net.ConnectivityManager
import android.net.Network
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.util.Rational
import android.view.SurfaceView
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.material3.adaptive.currentWindowAdaptiveInfoV2
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.toAndroidRectF
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.content.ContextCompat
import androidx.core.content.getSystemService
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.createSavedStateHandle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.viewmodel.initializer
import androidx.lifecycle.viewmodel.viewModelFactory
import io.github.victoria4dx.tsremote.live.ExoEngine
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.live.LiveState
import io.github.victoria4dx.tsremote.ui.Fold
import io.github.victoria4dx.tsremote.ui.LayoutChoice
import io.github.victoria4dx.tsremote.ui.RemoteActions
import io.github.victoria4dx.tsremote.ui.RemoteApp
import io.github.victoria4dx.tsremote.ui.RemoteViewModel
import io.github.victoria4dx.tsremote.ui.chooseLayout
import io.github.victoria4dx.tsremote.ui.parts.LocalPictureInPicture
import io.github.victoria4dx.tsremote.ui.parts.LocalVideoSurface
import io.github.victoria4dx.tsremote.ui.theme.RemoteTheme
import io.github.victoria4dx.tsremote.ui.theme.isDark
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch

/** Android 17: since then the home network needs a permission. */
private const val SDK_LOCAL_NETWORK = 37
private const val PERMISSION_LOCAL_NETWORK = "android.permission.ACCESS_LOCAL_NETWORK"
private const val ACTION_MUTE = "io.github.victoria4dx.tsremote.MUTE"

/** The only activity. It lives through changes of the window (see the manifest), the state is in [RemoteViewModel]. */
class MainActivity : ComponentActivity() {
    private val model: RemoteViewModel by viewModels {
        viewModelFactory { initializer { RemoteViewModel((application as RemoteApplication).container, createSavedStateHandle()) } }
    }

    private var inPictureInPicture by mutableStateOf(false)

    /** Where the picture is in the window: Android lets the small window grow out of it. */
    private val videoBounds = MutableStateFlow(Rect())

    private val askLocalNetwork = registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        model.setHomeNetworkBlocked(!granted)
        // Refused for good: Android doesn't show its question any more, only its settings help
        if (!granted && !shouldShowRequestPermissionRationale(PERMISSION_LOCAL_NETWORK)) openAppSettings()
    }

    private val muteReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) = model.setMuted(!model.state.value.live.muted)
    }

    private val networkCallback = object : ConnectivityManager.NetworkCallback() {
        private var current: Network? = null

        override fun onAvailable(network: Network) {
            val changed = current != null && current != network
            current = network
            if (changed) lifecycleScope.launch { model.onNetworkChanged() }
        }

        override fun onLost(network: Network) {
            lifecycleScope.launch { model.onNetworkChanged() }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        if (savedInstanceState == null) takeLink(intent)
        ContextCompat.registerReceiver(this, muteReceiver, IntentFilter(ACTION_MUTE), ContextCompat.RECEIVER_NOT_EXPORTED)
        addOnPictureInPictureModeChangedListener { inPictureInPicture = it.isInPictureInPictureMode }
        val actions = object : RemoteActions by model {
            override fun allowHomeNetwork() {
                if (Build.VERSION.SDK_INT >= SDK_LOCAL_NETWORK) askLocalNetwork.launch(PERMISSION_LOCAL_NETWORK)
            }
        }
        if (hasPictureInPicture()) {
            lifecycleScope.launch {
                val picture = model.state.map { Triple(it.live.phase == LivePhase.PLAYING && it.live.hasPicture && it.nav.page == null, it.live.aspect, it.live.muted) }
                combine(picture.distinctUntilChanged(), videoBounds) { live, _ -> live.first }.collect { setPictureInPictureParams(pictureParams(it)) }
            }
        }
        val engine = model.engine as? ExoEngine
        setContent {
            val state by model.state.collectAsStateWithLifecycle()
            val dark = isDark(state.settings.theme)
            // The icons of the system lie on the colours of the app, which can be other ones than those of the system
            LaunchedEffect(dark) {
                enableEdgeToEdge(
                    SystemBarStyle.auto(Color.TRANSPARENT, Color.TRANSPARENT) { dark },
                    SystemBarStyle.auto(Color.argb(0xe6, 0xff, 0xff, 0xff), Color.argb(0x80, 0x1b, 0x1b, 0x1b)) { dark },
                )
            }
            RemoteTheme(state.settings.theme, state.settings.systemColors) {
                val surface: @Composable (Modifier) -> Unit = remember { { VideoSurface(engine, ::onVideoMoved, it) } }
                CompositionLocalProvider(
                    LocalVideoSurface provides surface,
                    LocalPictureInPicture provides if (hasPictureInPicture()) ::enterPicture else null,
                ) {
                    RemoteApp(state, actions, model.thumbnails, currentLayout(), model.messages, inPictureInPicture)
                }
            }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        takeLink(intent)
    }

    /** A pairing link from the camera app or a browser. The app shows it and asks before it sends anything. */
    private fun takeLink(intent: Intent) {
        val link = intent.takeIf { it.action == Intent.ACTION_VIEW }?.data ?: return
        model.offerLink(link.toString())
    }

    override fun onStart() {
        super.onStart()
        checkLocalNetwork()
        getSystemService<ConnectivityManager>()?.registerDefaultNetworkCallback(networkCallback)
        model.onVisible()
    }

    override fun onStop() {
        super.onStop()
        getSystemService<ConnectivityManager>()?.unregisterNetworkCallback(networkCallback)
        if (!isChangingConfigurations) model.onHidden()
    }

    override fun onDestroy() {
        super.onDestroy()
        unregisterReceiver(muteReceiver)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (!hasFocus) model.onFocusLost()
    }

    private fun checkLocalNetwork() {
        val blocked = Build.VERSION.SDK_INT >= SDK_LOCAL_NETWORK &&
            ContextCompat.checkSelfPermission(this, PERMISSION_LOCAL_NETWORK) != PackageManager.PERMISSION_GRANTED
        model.setHomeNetworkBlocked(blocked)
    }

    private fun openAppSettings() =
        startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)))

    // Picture-in-picture

    private fun hasPictureInPicture() = packageManager.hasSystemFeature(PackageManager.FEATURE_PICTURE_IN_PICTURE)

    private fun onVideoMoved(bounds: Rect) {
        if (!isInPictureInPictureMode) videoBounds.value = bounds
    }

    private fun pictureParams(automatic: Boolean): PictureInPictureParams {
        val live = model.state.value.live
        val builder = PictureInPictureParams.Builder().setAspectRatio(live.pictureRatio()).setActions(listOf(muteAction(live.muted)))
        if (!videoBounds.value.isEmpty) builder.setSourceRectHint(videoBounds.value)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) builder.setAutoEnterEnabled(automatic).setSeamlessResizeEnabled(true)
        return builder.build()
    }

    /** Android allows shapes up to 2.39 : 1. */
    private fun LiveState.pictureRatio() = Rational((aspect.coerceIn(0.42f, 2.39f) * 1000).toInt(), 1000)

    private fun muteAction(muted: Boolean): RemoteAction {
        val text = getString(if (muted) R.string.sound_on else R.string.sound_off)
        val intent = PendingIntent.getBroadcast(
            this, 0, Intent(ACTION_MUTE).setPackage(packageName), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        return RemoteAction(Icon.createWithResource(this, if (muted) R.drawable.ic_volume_off else R.drawable.ic_volume_up), text, text, intent)
    }

    private fun enterPicture() {
        try {
            enterPictureInPictureMode(pictureParams(true))
        } catch (_: IllegalStateException) {
            // Not allowed at the moment, for example in a locked task: the app stays as it is
        }
    }

    override fun onUserLeaveHint() {
        super.onUserLeaveHint()
        val live = model.state.value.live
        // Newer versions do this by themselves, see setAutoEnterEnabled
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S && hasPictureInPicture() && live.phase == LivePhase.PLAYING && live.hasPicture && model.state.value.nav.page == null) enterPicture()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        model.onWindowChanged()
    }
}

@Composable
private fun VideoSurface(engine: ExoEngine?, onMoved: (Rect) -> Unit, modifier: Modifier) {
    AndroidView(
        factory = { context -> SurfaceView(context).also { engine?.showOn(it) } },
        modifier = modifier.onGloballyPositioned { onMoved(it.boundsInWindow().toAndroidRectF().run { Rect().also(::roundOut) }) },
        onRelease = { engine?.hideFrom(it) },
    )
}

/** The size of the window and its hinges, as [chooseLayout] wants them. */
@Composable
private fun currentLayout(): LayoutChoice {
    val density = LocalDensity.current
    val size = LocalWindowInfo.current.containerSize
    val hinges = currentWindowAdaptiveInfoV2().windowPosture.hingeList
    return remember(density, size, hinges) {
        with(density) {
            chooseLayout(
                size.width.toDp().value, size.height.toDp().value,
                hinges.map {
                    Fold(
                        vertical = it.isVertical, halfOpened = !it.isFlat, separating = it.isSeparating,
                        left = it.bounds.left.toDp().value, top = it.bounds.top.toDp().value,
                        right = it.bounds.right.toDp().value, bottom = it.bounds.bottom.toDp().value,
                    )
                },
            )
        }
    }
}
