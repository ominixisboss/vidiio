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

    @Test
    fun `outdated notice is replaced by the clean One Pace description`() {
        val blurb = "One Piece without the filler, cut to follow the manga."
        assertEquals(blurb, cleanOnePaceDescription("!! OUTDATED !! Get the new addon here: https://onepace.e6ip.com/"))
        assertEquals(blurb, cleanOnePaceDescription("!!!!!! OUTDATED !!!!!! Get the new addon here: https://onepace.e6ip.com/"))
    }

    @Test
    fun `outdated lines are dropped but a real description stays`() {
        assertEquals(
            "Fan edit of One Piece\nNo filler.",
            cleanOnePaceDescription("Fan edit of One Piece\n!! OUTDATED !! Get the new addon here: https://onepace.e6ip.com/\nNo filler."),
        )
        assertEquals("No filler.", cleanOnePaceDescription("No filler."))
        assertEquals(null, cleanOnePaceDescription(""))
        assertEquals(null, cleanOnePaceDescription(null))
    }
}
