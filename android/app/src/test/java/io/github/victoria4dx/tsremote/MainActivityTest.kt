package io.github.victoria4dx.tsremote

import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.net.Uri
import androidx.activity.viewModels
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.junit4.v2.createEmptyComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.lifecycle.Lifecycle
import androidx.test.core.app.ActivityScenario
import androidx.test.core.app.ApplicationProvider
import androidx.test.platform.app.InstrumentationRegistry
import io.github.victoria4dx.tsremote.ui.Page
import io.github.victoria4dx.tsremote.ui.PageKind
import io.github.victoria4dx.tsremote.ui.RemoteViewModel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

/** The real activity from its manifest entry on. */
@RunWith(RobolectricTestRunner::class)
class MainActivityTest {
    @get:Rule
    val compose = createEmptyComposeRule()

    private val app: RemoteApplication = ApplicationProvider.getApplicationContext()
    private val link = "tsreader://pair?v=1&c=ABCDEFGHJKMN&f=lz908JZz19wFb0xOQH-NUeN6lj_SuV60rqIUettk2iY&a=127.0.0.1:9&n=Garage"

    private fun text(id: Int, vararg arguments: Any) = compose.onNodeWithText(app.getString(id, *arguments))

    private fun viewIntent(uri: String) = Intent(Intent.ACTION_VIEW, Uri.parse(uri)).setPackage(app.packageName)

    @Test
    fun `starts with the pairing and takes the typed code`() {
        ActivityScenario.launch(MainActivity::class.java).use {
            text(R.string.pair_start).assertIsNotEnabled()
            text(R.string.pair_address).performTextInput("127.0.0.1:9")
            text(R.string.pair_code).performTextInput("abcd-efgh jkmn")
            compose.onNodeWithText("ABCD-EFGH-JKMN").assertIsDisplayed()
            text(R.string.pair_start).assertIsEnabled()
        }
    }

    @Test
    fun `a link opens the app with a question, also when it runs already`() {
        ActivityScenario.launch<MainActivity>(viewIntent(link)).use { scenario ->
            compose.onNodeWithText("Garage").assertIsDisplayed()
            text(R.string.pair_confirm_hint, "ABCD-EFGH-JKMN").assertIsDisplayed()
            text(R.string.cancel).performClick()
            compose.onNodeWithText("Garage").assertDoesNotExist()
            val second = viewIntent(link.replace("Garage", "Attic"))
            scenario.onActivity { InstrumentationRegistry.getInstrumentation().callActivityOnNewIntent(it, second) }
            compose.onNodeWithText("Attic").assertIsDisplayed()
        }
    }

    @Test
    fun `lives through the end of its process and keeps its place`() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            text(R.string.pair_start).assertIsDisplayed()
            scenario.onActivity { activity ->
                val model: RemoteViewModel by activity.viewModels()
                model.openPage(Page(PageKind.SETTINGS))
            }
            text(R.string.quality_at_home).assertIsDisplayed()
            scenario.recreate()
            text(R.string.quality_at_home).assertIsDisplayed()
            compose.onNodeWithContentDescription(app.getString(R.string.back)).performClick()
            text(R.string.pair_start).assertIsDisplayed()
            scenario.moveToState(Lifecycle.State.CREATED)
            scenario.moveToState(Lifecycle.State.RESUMED)
        }
    }

    @Test
    fun `offers nothing to other apps but the activity`() {
        val info = app.packageManager.getPackageInfo(
            app.packageName, PackageManager.GET_ACTIVITIES or PackageManager.GET_SERVICES or PackageManager.GET_RECEIVERS or PackageManager.GET_PROVIDERS,
        )
        val exported = listOfNotNull(info.activities, info.services, info.receivers, info.providers).flatMap { it.toList() }.filter { it.exported }.map { it.name }
        // The second one belongs to the tools for these tests and isn't in a release
        assertEquals(listOf(MainActivity::class.java.name), exported - "androidx.activity.ComponentActivity" - "androidx.compose.ui.tooling.PreviewActivity")
        assertTrue(info.applicationInfo!!.flags and ApplicationInfo.FLAG_ALLOW_BACKUP == 0)
        assertNull(app.packageManager.resolveActivity(viewIntent("tsreader://other"), 0))
    }
}
