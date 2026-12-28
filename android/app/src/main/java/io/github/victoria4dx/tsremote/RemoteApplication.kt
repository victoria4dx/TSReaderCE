package io.github.victoria4dx.tsremote

import android.app.Application

class RemoteApplication : Application() {
    val container by lazy { AppContainer.create(this) }
}
