package io.github.victoria4dx.tsremote.ui

import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.Saver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.staticCompositionLocalOf
import kotlin.reflect.KProperty

/**
 * What was typed, chosen, opened and scrolled, but not sent yet. It is kept in one place outside of the layouts: unfolding
 * the device takes one layout away and builds another one, and a half typed frequency has to be in both.
 */
class Drafts internal constructor(private val values: MutableMap<String, Any?> = mutableStateMapOf()) {
    private val lists = mutableMapOf<String, LazyListState>()

    operator fun contains(key: String) = key in values
    operator fun get(key: String): Any? = values[key]
    operator fun set(key: String, value: Any?) {
        values[key] = value
    }

    /** The place in a list. The same list must not be on the screen twice. */
    fun list(key: String): LazyListState = lists.getOrPut(key) { LazyListState() }

    companion object {
        /** Only what fits into a Bundle is put into [values]: text, numbers, enums and lists of numbers. */
        val saver = Saver<Drafts, ArrayList<Any?>>(
            save = { drafts ->
                arrayListOf(
                    HashMap(drafts.values),
                    HashMap(drafts.lists.mapValues { (_, list) -> arrayListOf(list.firstVisibleItemIndex, list.firstVisibleItemScrollOffset) }),
                )
            },
            restore = { saved ->
                Drafts(mutableStateMapOf<String, Any?>().apply { for ((key, value) in saved[0] as Map<*, *>) put(key as String, value) }).apply {
                    for ((key, place) in saved[1] as Map<*, *>) {
                        val (index, offset) = (place as List<*>).map { it as Int }
                        lists[key as String] = LazyListState(index, offset)
                    }
                }
            },
        )
    }
}

val LocalDrafts = staticCompositionLocalOf<Drafts> { error("No drafts") }

@Composable
fun rememberDrafts(): Drafts = rememberSaveable(saver = Drafts.saver) { Drafts() }

/** One value of the [Drafts]. As long as nobody changed it, it has the value it begins with. */
class Draft<T> internal constructor(private val drafts: Drafts, private val key: String, private val initial: T) {
    @Suppress("UNCHECKED_CAST")
    operator fun getValue(owner: Any?, property: KProperty<*>): T = if (key in drafts) drafts[key] as T else initial

    operator fun setValue(owner: Any?, property: KProperty<*>, value: T) {
        drafts[key] = value
    }
}

/** Like `rememberSaveable`, but by name instead of by the place in the layout. */
@Composable
fun <T> rememberDraft(key: String, initial: () -> T): Draft<T> {
    val drafts = LocalDrafts.current
    return remember(drafts, key) { Draft(drafts, key, initial()) }
}
