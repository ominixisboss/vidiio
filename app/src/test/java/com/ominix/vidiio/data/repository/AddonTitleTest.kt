package com.ominix.vidiio.data.repository

import org.junit.Assert.assertEquals
import org.junit.Test

class AddonTitleTest {

    @Test
    fun `outdated banner is dropped from the addon title`() {
        assertEquals("One Pace", cleanAddonTitle("OUTDATED - CHECK DESCRIPTION - One Pace"))
        assertEquals("One Pace", cleanAddonTitle("OUTDATED - One Pace"))
        assertEquals("One Pace", cleanAddonTitle("  outdated - check description - One Pace  "))
    }

    @Test
    fun `plain titles are kept as they are`() {
        assertEquals("One Pace", cleanAddonTitle("One Pace"))
        assertEquals("Muhn Pace", cleanAddonTitle("Muhn Pace"))
        assertEquals("", cleanAddonTitle(""))
    }
}
