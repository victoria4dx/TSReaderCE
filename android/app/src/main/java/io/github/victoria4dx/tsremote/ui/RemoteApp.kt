package io.github.victoria4dx.tsremote.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.PrimaryTabRow
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.movableContentOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import io.github.victoria4dx.tsremote.R
import io.github.victoria4dx.tsremote.live.LivePhase
import io.github.victoria4dx.tsremote.ui.pages.AboutPage
import io.github.victoria4dx.tsremote.ui.pages.AlignPage
import io.github.victoria4dx.tsremote.ui.pages.GuidePage
import io.github.victoria4dx.tsremote.ui.pages.LicensePage
import io.github.victoria4dx.tsremote.ui.pages.PageFrame
import io.github.victoria4dx.tsremote.ui.pages.PairPage
import io.github.victoria4dx.tsremote.ui.pages.PcsPage
import io.github.victoria4dx.tsremote.ui.pages.ProfilesPage
import io.github.victoria4dx.tsremote.ui.pages.SettingsPage
import io.github.victoria4dx.tsremote.ui.panes.DishCard
import io.github.victoria4dx.tsremote.ui.panes.DishPane
import io.github.victoria4dx.tsremote.ui.panes.MorePane
import io.github.victoria4dx.tsremote.ui.panes.NoInstance
import io.github.victoria4dx.tsremote.ui.panes.ProgramsPane
import io.github.victoria4dx.tsremote.ui.panes.ScanForm
import io.github.victoria4dx.tsremote.ui.panes.TunePane
import io.github.victoria4dx.tsremote.ui.panes.rememberScanResults
import io.github.victoria4dx.tsremote.ui.panes.scanResults
import io.github.victoria4dx.tsremote.ui.parts.LiveBox
import io.github.victoria4dx.tsremote.ui.parts.LocalVideoSurface
import io.github.victoria4dx.tsremote.ui.parts.Picture
import io.github.victoria4dx.tsremote.ui.parts.FolderDialog
import io.github.victoria4dx.tsremote.ui.parts.KeyDialog
import io.github.victoria4dx.tsremote.ui.parts.RecordingCard
import io.github.victoria4dx.tsremote.ui.parts.SignalCard
import io.github.victoria4dx.tsremote.ui.parts.SignalStrip
import io.github.victoria4dx.tsremote.ui.parts.Symbol
import io.github.victoria4dx.tsremote.ui.parts.TuningCard
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.emptyFlow

/** Everything the layouts share. [video] is one surface that moves from layout to layout without being made again. */
private class Parts(
    val state: UiState,
    val actions: RemoteActions,
    val thumbnails: Thumbnails,
    val video: @Composable (Modifier) -> Unit,
) {
    val align: () -> Unit = { actions.openPage(Page(PageKind.ALIGN)) }
}

/**
 * The whole app. Chooses among the layouts by [layout]; what is shown comes from [state] alone, so another size of the
 * window never loses anything.
 */
@Composable
fun RemoteApp(
    state: UiState,
    actions: RemoteActions,
    thumbnails: Thumbnails,
    layout: LayoutChoice,
    messages: Flow<Message> = emptyFlow(),
    inPictureInPicture: Boolean = false,
    drafts: Drafts = rememberDrafts(),
) {
    val surface = LocalVideoSurface.current
    val video = remember(surface) { movableContentOf<Modifier> { modifier -> surface(modifier) } }
    val parts = Parts(state, actions, thumbnails, video)
    val snackbar = remember { SnackbarHostState() }
    val resources = LocalResources.current
    LaunchedEffect(messages) {
        // The newest one takes the place of the one before
        messages.collectLatest { message ->
            val text = message.text ?: if (message.argument != null) resources.getString(message.resource, message.argument) else resources.getString(message.resource)
            snackbar.showSnackbar(text)
        }
    }
    val page = state.nav.page
    val watching = state.live.phase == LivePhase.PLAYING && state.live.hasPicture && state.settings.keepScreenOn
    KeepScreenOn(watching || page?.kind == PageKind.ALIGN)
    if (inPictureInPicture) {
        Picture(state.live, Modifier.fillMaxSize(), video)
        return
    }
    val wide = layout.mode != LayoutMode.COMPACT && layout.mode != LayoutMode.COMPACT_LANDSCAPE && layout.mode != LayoutMode.TABLETOP
    // Back goes out of the app from the first section only
    BackHandler(enabled = state.nav.fullscreen || page != null || state.host != null && state.nav.section != Section.LIVE) { actions.back() }
    CompositionLocalProvider(LocalDrafts provides drafts) {
        Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
            Box(Modifier.fillMaxSize()) {
                when {
                    state.nav.fullscreen && state.live.running -> LiveBox(state, actions, video, Modifier.fillMaxSize())
                    state.host == null && page?.kind !in setOf(PageKind.ABOUT, PageKind.LICENSE, PageKind.SETTINGS) -> PairPage(state, actions, wide)
                    page != null -> PageContent(page, state, actions, wide)
                    else -> when (layout.mode) {
                        LayoutMode.COMPACT -> CompactLayout(parts)
                        LayoutMode.COMPACT_LANDSCAPE -> LandscapeLayout(parts)
                        LayoutMode.TABLETOP -> TabletopLayout(parts, layout)
                        LayoutMode.STACKED -> StackedLayout(parts, layout.tall)
                        LayoutMode.TWO_PANE -> TwoPaneLayout(parts, layout)
                        LayoutMode.DASHBOARD -> DashboardLayout(parts)
                    }
                }
                val above = if (layout.mode == LayoutMode.COMPACT && page == null && state.host != null) 88.dp else 16.dp
                SnackbarHost(
                    snackbar,
                    Modifier.align(Alignment.BottomCenter).windowInsetsPadding(WindowInsets.safeDrawing).padding(bottom = above).widthIn(max = 600.dp),
                )
            }
        }
    }
    state.key?.let { KeyDialog(it, actions) }
    state.folders?.let { FolderDialog(it, actions) }
    state.question?.let { QuestionDialog(it, actions) }
}

@Composable
private fun KeepScreenOn(on: Boolean) {
    val view = LocalView.current
    DisposableEffect(view, on) {
        view.keepScreenOn = on
        onDispose { view.keepScreenOn = false }
    }
}

@Composable
private fun PageContent(page: Page, state: UiState, actions: RemoteActions, wide: Boolean) = when (page.kind) {
    PageKind.PROFILES -> ProfilesPage(state, actions, wide)
    PageKind.RECORD -> PageFrame(stringResource(R.string.recording), actions::back, wide) {
        Column(Modifier.verticalScroll(rememberScrollState()).padding(12.dp)) { RecordingCard(state, actions, title = null) }
    }
    PageKind.GUIDE -> GuidePage(page.arg, state, actions, wide)
    PageKind.ALIGN -> AlignPage(state, actions)
    PageKind.PCS -> PcsPage(state, actions, wide)
    PageKind.PAIR -> PairPage(state, actions, wide)
    PageKind.SETTINGS -> SettingsPage(state, actions, wide)
    PageKind.ABOUT -> AboutPage(state, actions, wide)
    PageKind.LICENSE -> LicensePage(page.arg, actions, wide)
}

private fun sectionIcon(section: Section) = when (section) {
    Section.LIVE -> R.drawable.ic_live_tv
    Section.PROGRAMS -> R.drawable.ic_list
    Section.TUNE -> R.drawable.ic_tune
    Section.DISH -> R.drawable.ic_satellite_alt
    Section.MORE -> R.drawable.ic_more_horiz
}

private fun sectionName(section: Section) = when (section) {
    Section.LIVE -> R.string.section_live
    Section.PROGRAMS -> R.string.section_programs
    Section.TUNE -> R.string.section_tune
    Section.DISH -> R.string.section_dish
    Section.MORE -> R.string.section_more
}

/** Five names share the width of a phone, so they grow less than the other texts. */
@Composable
private fun SectionLabel(section: Section) {
    val density = LocalDensity.current
    CompositionLocalProvider(LocalDensity provides Density(density.density, density.fontScale.coerceAtMost(1.15f))) {
        Text(stringResource(sectionName(section)), maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** The picture in a phone: small as long as there is none. */
@Composable
private fun PhonePicture(parts: Parts, modifier: Modifier = Modifier) {
    val shape = if (parts.state.live.phase == LivePhase.OFF) Modifier.height(96.dp) else Modifier.aspectRatio(16f / 9f)
    LiveBox(parts.state, parts.actions, parts.video, modifier.fillMaxWidth().then(shape))
}

/** Level, tuning and recording, one below the other. */
@Composable
private fun LiveSection(parts: Parts, modifier: Modifier = Modifier, recording: Boolean = true) {
    if (parts.state.session.attached == 0) return Column(modifier.fillMaxSize(), Arrangement.Center) { NoInstance(parts.state, parts.actions) }
    Column(
        modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        SignalCard(parts.state.session, parts.align)
        if (recording) RecordingCard(parts.state, parts.actions)
        TuningCard(parts.state.session, parts.actions::tuneAgain)
    }
}

@Composable
private fun SectionContent(parts: Parts, section: Section, modifier: Modifier = Modifier, beside: Boolean = false, showLevel: Boolean = true) {
    val state = parts.state
    when (section) {
        // Beside the picture and the level the programs are the first thing to look for
        Section.LIVE -> if (beside) ProgramsPane(state, parts.actions, parts.thumbnails, modifier) else LiveSection(parts, modifier)
        Section.PROGRAMS -> ProgramsPane(state, parts.actions, parts.thumbnails, modifier)
        Section.TUNE -> TunePane(state, parts.actions, parts.thumbnails, modifier)
        Section.DISH -> DishPane(state, parts.actions, parts.align, modifier, showLevel = showLevel)
        Section.MORE -> MorePane(state, parts.actions, modifier)
    }
}

@Composable
private fun CompactLayout(parts: Parts) {
    val state = parts.state
    Column(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))) {
        ProfileHeader(state, parts.actions, Modifier.fillMaxWidth())
        StateBanner(state, parts.actions)
        if (state.session.attached != 0 || state.live.running) PhonePicture(parts)
        // The live section begins with the same numbers, larger
        if (state.session.status != null && state.nav.section != Section.LIVE) SignalStrip(state.session, parts.align)
        Box(Modifier.weight(1f)) { SectionContent(parts, state.nav.section, showLevel = false) }
        NavigationBar {
            for (section in Section.entries) {
                NavigationBarItem(
                    state.nav.section == section, { parts.actions.openSection(section) }, { Symbol(sectionIcon(section)) },
                    label = { SectionLabel(section) },
                )
            }
        }
    }
}

/** The sections at the side. The live section is the same as the programs there: picture and level are always visible. */
@Composable
private fun Rail(parts: Parts, modifier: Modifier = Modifier) {
    val section = parts.state.nav.section
    NavigationRail(modifier.fillMaxHeight(), containerColor = MaterialTheme.colorScheme.surfaceContainer) {
        Column(Modifier.fillMaxHeight().verticalScroll(rememberScrollState()), Arrangement.spacedBy(4.dp, Alignment.CenterVertically)) {
            for (s in Section.entries.drop(1)) {
                val chosen = section == s || section == Section.LIVE && s == Section.PROGRAMS
                NavigationRailItem(
                    chosen, { parts.actions.openSection(if (s == Section.PROGRAMS) Section.LIVE else s) }, { Symbol(sectionIcon(s)) },
                    label = { SectionLabel(s) },
                )
            }
        }
    }
}

/** A phone on its side: the picture stays, the section scrolls beside it. */
@Composable
private fun LandscapeLayout(parts: Parts) {
    val state = parts.state
    Row(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing)) {
        Rail(parts)
        Column(Modifier.weight(1.1f).fillMaxHeight()) {
            StateBanner(state, parts.actions)
            LiveBox(state, parts.actions, parts.video, Modifier.fillMaxWidth().weight(1f))
            if (state.session.status != null) SignalStrip(state.session, parts.align)
        }
        Column(Modifier.weight(1f).fillMaxHeight()) {
            ProfileHeader(state, parts.actions, Modifier.fillMaxWidth())
            SectionContent(parts, state.nav.section, Modifier.weight(1f), beside = true, showLevel = false)
        }
    }
}

/** Standing on a table: the picture on the half that stands up, the hands on the other one. */
@Composable
private fun TabletopLayout(parts: Parts, layout: LayoutChoice) {
    val state = parts.state
    val top = (layout.splitStart ?: 0f).dp
    val hinge = ((layout.splitEnd ?: 0f) - (layout.splitStart ?: 0f)).coerceAtLeast(0f).dp
    Column(Modifier.fillMaxSize()) {
        Box(Modifier.fillMaxWidth().height(top).background(Color.Black).windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))) {
            LiveBox(state, parts.actions, parts.video, Modifier.fillMaxSize())
        }
        Spacer(Modifier.height(hinge))
        val below = Modifier.weight(1f).consumeWindowInsets(PaddingValues(top = 1000.dp))
            .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Bottom + WindowInsetsSides.Horizontal))
        Row(below) {
            Rail(parts)
            Column(Modifier.weight(1f).fillMaxHeight()) {
                StateBanner(state, parts.actions)
                Row(verticalAlignment = Alignment.CenterVertically) {
                    ProfileHeader(state, parts.actions, Modifier.weight(1f))
                    if (state.session.status != null) SignalStrip(state.session, parts.align, Modifier.weight(1f))
                }
                SectionContent(parts, state.nav.section, Modifier.weight(1f), beside = true, showLevel = false)
            }
        }
    }
}

/** Upright: the picture at the top, below it two columns, or beside it the level when the window is about square. */
@Composable
private fun StackedLayout(parts: Parts, tall: Boolean) {
    val state = parts.state
    Row(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing)) {
        Rail(parts)
        Column(Modifier.weight(1f).fillMaxHeight()) {
            ProfileHeader(state, parts.actions, Modifier.fillMaxWidth())
            StateBanner(state, parts.actions)
            if (tall) {
                LiveBox(state, parts.actions, parts.video, Modifier.fillMaxWidth().aspectRatio(16f / 9f))
                Row(Modifier.weight(1f)) {
                    LiveSection(parts, Modifier.weight(1f))
                    SectionContent(parts, state.nav.section, Modifier.weight(1.1f), beside = true, showLevel = false)
                }
            } else {
                LiveBox(state, parts.actions, parts.video, Modifier.fillMaxWidth().weight(0.9f))
                if (state.session.status != null) SignalStrip(state.session, parts.align)
                SectionContent(parts, state.nav.section, Modifier.weight(1f), beside = true, showLevel = false)
            }
        }
    }
}

/** Picture, level and details on the left, the section on the right. A hinge lies between the two. */
@Composable
private fun TwoPaneLayout(parts: Parts, layout: LayoutChoice) {
    val state = parts.state
    Row(Modifier.fillMaxSize()) {
        val insets = WindowInsets.safeDrawing
        val left: Modifier = if (layout.splitStart != null) Modifier.width(layout.splitStart.dp) else Modifier.weight(1.45f)
        Row(left.fillMaxHeight().windowInsetsPadding(insets.only(WindowInsetsSides.Start + WindowInsetsSides.Vertical))) {
            Rail(parts)
            Column(Modifier.weight(1f).fillMaxHeight()) {
                LiveBox(state, parts.actions, parts.video, Modifier.fillMaxWidth().aspectRatio(16f / 9f))
                LiveSection(parts, Modifier.weight(1f))
            }
        }
        if (layout.splitStart != null && layout.splitEnd != null) Spacer(Modifier.width((layout.splitEnd - layout.splitStart).dp))
        Column(Modifier.weight(1f).fillMaxHeight().windowInsetsPadding(insets.only(WindowInsetsSides.End + WindowInsetsSides.Vertical))) {
            ProfileHeader(state, parts.actions, Modifier.fillMaxWidth())
            StateBanner(state, parts.actions)
            SectionContent(parts, state.nav.section, Modifier.weight(1f), beside = true, showLevel = false)
        }
    }
}

private val DASHBOARD_PARTS = listOf(TunePart.SATELLITES, TunePart.ARC, TunePart.MANUAL, TunePart.RECENT)

/** The big tablet: programs or tuning, picture with level, and recording, dish and scan, all at the same time. */
@Composable
private fun DashboardLayout(parts: Parts) {
    val state = parts.state
    val actions = parts.actions
    Column(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing)) {
        DashboardBar(parts)
        StateBanner(state, actions)
        Row(Modifier.weight(1f).padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Column(Modifier.weight(1f).widthIn(min = 300.dp, max = 420.dp).fillMaxHeight()) {
                val tuning = state.nav.section == Section.TUNE
                PrimaryTabRow(if (tuning) 1 else 0, containerColor = Color.Transparent) {
                    Tab(!tuning, { actions.openSection(Section.LIVE) }, Modifier.heightIn(min = 48.dp), text = { Text(stringResource(R.string.section_programs)) })
                    Tab(tuning, { actions.openSection(Section.TUNE) }, Modifier.heightIn(min = 48.dp), text = { Text(stringResource(R.string.section_tune)) })
                }
                val padding = PaddingValues(vertical = 12.dp)
                if (tuning) TunePane(state, actions, parts.thumbnails, Modifier.weight(1f), DASHBOARD_PARTS, padding)
                else ProgramsPane(state, actions, parts.thumbnails, Modifier.weight(1f), padding)
            }
            BoxWithConstraints(Modifier.weight(2.1f).fillMaxHeight()) {
                // As large as the picture can be, but the graph below keeps its place
                val height = min(maxWidth * 9 / 16, maxHeight * 0.6f)
                val graph = if (maxHeight >= 800.dp) 200.dp else 120.dp
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    LiveBox(state, actions, parts.video, Modifier.fillMaxWidth().height(height))
                    Row(Modifier.fillMaxWidth().weight(1f).padding(bottom = 12.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        Box(Modifier.weight(1.3f).fillMaxHeight().verticalScroll(rememberScrollState())) {
                            SignalCard(state.session, parts.align, graphHeight = graph)
                        }
                        Box(Modifier.weight(1f).fillMaxHeight().verticalScroll(rememberScrollState())) {
                            TuningCard(state.session, actions::tuneAgain)
                        }
                    }
                }
            }
            SidePanel(parts, Modifier.weight(1.05f).widthIn(min = 310.dp, max = 440.dp).fillMaxHeight())
        }
    }
}

/** The running TSReaders side by side, the PC and the rest at the right. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun DashboardBar(parts: Parts) {
    val state = parts.state
    val actions = parts.actions
    Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        ProfileHeader(state, actions, Modifier.widthIn(max = 420.dp))
        FlowRow(Modifier.weight(1f).padding(horizontal = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), maxLines = 1) {
            for (instance in state.session.instances.filter { it.instance != state.session.attached }) {
                val profile = state.session.profiles.firstOrNull { it.instance == instance.instance } ?: continue
                Surface(onClick = { actions.openProfile(profile) }, shape = MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.surfaceContainerHigh) {
                    Row(Modifier.heightIn(min = 48.dp).padding(horizontal = 14.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Symbol(if (instance.recording) R.drawable.ic_fiber_manual_record else R.drawable.ic_sensors, if (instance.recording) stringResource(R.string.profile_recording) else null, Modifier.size(18.dp))
                        Text(instance.title, style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                }
            }
        }
        state.session.selectedProgram?.let { program ->
            BarButton(R.drawable.ic_event_note, R.string.guide) { actions.openPage(Page(PageKind.GUIDE, program.program)) }
        }
        BarButton(R.drawable.ic_computer, R.string.pcs) { actions.openPage(Page(PageKind.PCS)) }
        BarButton(R.drawable.ic_settings, R.string.settings) { actions.openPage(Page(PageKind.SETTINGS)) }
        BarButton(R.drawable.ic_info, R.string.about) { actions.openPage(Page(PageKind.ABOUT)) }
    }
}

@Composable
private fun BarButton(icon: Int, name: Int, onClick: () -> Unit) =
    IconButton(onClick, Modifier.size(56.dp)) { Symbol(icon, stringResource(name)) }

/** Recording, dish and scan in one column that is always there. */
@Composable
private fun SidePanel(parts: Parts, modifier: Modifier) {
    val state = parts.state
    val results = rememberScanResults(state)
    LazyColumn(modifier.clipToBounds(), contentPadding = PaddingValues(vertical = 12.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        item(key = "recording") { RecordingCard(state, parts.actions) }
        if (state.session.canMoveDish) item(key = "dish") { DishCard(state, parts.actions, title = stringResource(R.string.dish)) }
        if (state.session.status?.can?.scan == true) {
            item(key = "scan") { ScanForm(state, parts.actions, title = stringResource(R.string.scan)) }
            scanResults(state, parts.actions, results)
        }
    }
}
