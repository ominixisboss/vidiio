package com.ominix.vidiio.data.update

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AppUpdaterTest {
    private val assetNames = listOf(
        "vidiio-v2.1.0-arm64-v8a.apk",
        "vidiio-v2.1.0-armeabi-v7a.apk",
        "vidiio-v2.1.0-universal.apk",
        "vidiio-v2.1.0-x86_64.apk",
    )

    @Test fun `picks the arm64 split for an arm64 phone`() {
        assertEquals(
            "vidiio-v2.1.0-arm64-v8a.apk",
            AppUpdater.pickApkName(assetNames, listOf("arm64-v8a", "armeabi-v7a", "armeabi"))
        )
    }

    @Test fun `picks the split matching the installed app ABI first`() {
        // A 64-bit TV running the 32-bit split must get the 32-bit split again.
        assertEquals(
            "vidiio-v2.1.0-armeabi-v7a.apk",
            AppUpdater.pickApkName(assetNames, listOf("armeabi-v7a", "arm64-v8a"))
        )
    }

    @Test fun `picks x86_64 for an x86_64 device`() {
        assertEquals("vidiio-v2.1.0-x86_64.apk", AppUpdater.pickApkName(assetNames, listOf("x86_64", "x86")))
    }

    @Test fun `falls back to universal when no split matches the device ABI`() {
        // An x86-only device has no x86 split asset: only the universal APK can run there.
        assertEquals(
            "vidiio-v2.1.0-universal.apk",
            AppUpdater.pickApkName(assetNames, listOf("x86", "armeabi"))
        )
    }

    @Test fun `universal is used when the release has no per-ABI splits`() {
        val older = listOf("vidiio-v2.0.3-universal.apk")
        assertEquals("vidiio-v2.0.3-universal.apk", AppUpdater.pickApkName(older, listOf("arm64-v8a")))
    }

    @Test fun `first APK is used when there is no split or universal name`() {
        val names = listOf("notes.txt", "Vidiio-2.2.0.apk", "Vidiio-2.2.0-arm64-v8a.apk")
        // The ABI split still wins for an arm64 device.
        assertEquals("Vidiio-2.2.0-arm64-v8a.apk", AppUpdater.pickApkName(names, listOf("arm64-v8a")))
        // Without a matching ABI, the plain name is the last resort.
        assertEquals("Vidiio-2.2.0.apk", AppUpdater.pickApkName(listOf("notes.txt", "Vidiio-2.2.0.apk"), listOf("x86")))
    }

    @Test fun `no APK asset means no update`() {
        assertNull(AppUpdater.pickApkName(listOf("notes.txt", "checksums.sha256"), listOf("arm64-v8a")))
    }

    @Test fun `ABI match ignores case and works with underscores`() {
        assertEquals("vidiio-2.2.0-ARM64-V8A.APK", AppUpdater.pickApkName(listOf("vidiio-2.2.0-ARM64-V8A.APK"), listOf("arm64-v8a")))
        assertEquals("vidiio-2.2.0_x86_64.apk", AppUpdater.pickApkName(listOf("vidiio-2.2.0_x86_64.apk"), listOf("x86_64")))
    }

    @Test fun `version comparison`() {
        assertTrue(AppUpdater.isNewer("2.1.0", "2.0.3b"))
        assertTrue(AppUpdater.isNewer("2.1.1", "2.1.0"))
        assertFalse(AppUpdater.isNewer("2.1.0", "2.1.0"))
        assertFalse(AppUpdater.isNewer("2.0.9", "2.1.0"))
    }
}
