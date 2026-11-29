package com.ominix.vidiio.ui.player.components

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Download
import com.ominix.vidiio.ui.components.tvClickable
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.ui.unit.sp
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import coil.compose.AsyncImage
import com.ominix.vidiio.data.model.Episode
import com.ominix.vidiio.data.model.Movie
import com.ominix.vidiio.data.model.StreamSource
import com.ominix.vidiio.data.repository.SourceHealth
import com.ominix.vidiio.ui.components.SourceHealthBadge

/**
 * Episode picker for the player: a slim panel with a row of season chips and one compact line per
 * episode (number, title, a marker on the one playing). No thumbnails or synopses - those are on the
 * Details page; here the job is to get to another episode quickly.
 */
@Composable
fun EpisodeSidebar(
    movie: Movie,
    currentEpisode: Episode?,
    onEpisodeSelect: (Episode) -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier
) {
    val seasons = movie.seasons.filter { it.episodes.isNotEmpty() }.sortedBy { it.seasonNumber }
    var selectedSeason by remember(movie.id, currentEpisode?.seasonNumber) {
        mutableIntStateOf(
            seasons.firstOrNull { it.seasonNumber == currentEpisode?.seasonNumber }?.seasonNumber
                ?: seasons.firstOrNull()?.seasonNumber ?: 0
        )
    }
    val playingFocus = androidx.compose.runtime.remember { androidx.compose.ui.focus.FocusRequester() }
    val episodes = seasons.firstOrNull { it.seasonNumber == selectedSeason }?.episodes.orEmpty()
        .sortedBy { it.episodeNumber }
    // Put the remote on the episode that is playing as soon as the panel opens, so it is never left on nothing.
    androidx.compose.runtime.LaunchedEffect(selectedSeason, episodes.size) {
        kotlinx.coroutines.delay(150)
        runCatching { playingFocus.requestFocus() }
    }

    Surface(
        modifier = modifier
            .fillMaxHeight()
            .width(280.dp),
        // Solid and dark with explicit light text: the theme surface can be light, and the video shows through a translucent one.
        color = Color(0xFF14161B),
        contentColor = Color.White
    ) {
        Column(modifier = Modifier.padding(horizontal = 12.dp, vertical = 12.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.fillMaxWidth()) {
                Text(
                    "Episodes",
                    style = MaterialTheme.typography.titleMedium,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.weight(1f)
                )
                IconButton(onClick = onClose, modifier = Modifier.size(32.dp)) {
                    Icon(Icons.Rounded.Close, contentDescription = "Close", modifier = Modifier.size(18.dp))
                }
            }

            if (seasons.size > 1) {
                Spacer(Modifier.height(8.dp))
                LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    items(seasons, key = { it.seasonNumber }) { season ->
                        val chosen = season.seasonNumber == selectedSeason
                        Text(
                            text = season.name ?: "S${season.seasonNumber}",
                            fontSize = 12.sp,
                            fontWeight = if (chosen) FontWeight.Bold else FontWeight.Medium,
                            color = Color.White,
                            maxLines = 1,
                            modifier = Modifier
                                .tvClickable(onClick = { selectedSeason = season.seasonNumber }, shape = RoundedCornerShape(50))
                                .background(if (chosen) MaterialTheme.colorScheme.primary else Color.White.copy(alpha = 0.08f))
                                .padding(horizontal = 10.dp, vertical = 5.dp)
                        )
                    }
                }
            }

            Spacer(Modifier.height(8.dp))

            LazyColumn(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                // Keyed by position too: an addon's episode list can repeat an id.
                itemsIndexed(episodes, key = { i, e -> "${e.id}#$i" }) { _, episode ->
                    EpisodeItem(
                        episode = episode,
                        isSelected = episode.id == currentEpisode?.id,
                        onClick = { onEpisodeSelect(episode) },
                        modifier = if (episode.id == currentEpisode?.id) Modifier.focusRequester(playingFocus) else Modifier
                    )
                }
            }
        }
    }
}

/** One compact line: number, title, and a marker when it is the episode playing. */
@Composable
fun EpisodeItem(
    episode: Episode,
    isSelected: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = modifier
            .fillMaxWidth()
            .tvClickable(onClick = onClick, shape = RoundedCornerShape(8.dp))
            .background(if (isSelected) MaterialTheme.colorScheme.primary.copy(alpha = 0.22f) else Color.Transparent)
            .padding(horizontal = 8.dp, vertical = 7.dp)
    ) {
        Text(
            text = "${episode.episodeNumber}",
            fontSize = 12.sp,
            fontWeight = FontWeight.Bold,
            color = if (isSelected) MaterialTheme.colorScheme.primary else Color.White.copy(alpha = 0.7f),
            modifier = Modifier.width(26.dp)
        )
        Text(
            text = episode.name,
            color = Color.White,
            fontSize = 13.sp,
            fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Normal,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f)
        )
        if (isSelected) {
            Icon(Icons.Rounded.PlayArrow, contentDescription = "Playing", tint = MaterialTheme.colorScheme.primary, modifier = Modifier.size(16.dp))
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SourcesPanel(
    movieTitle: String = "Video Stream",
    episodeTitle: String? = null,
    sources: List<StreamSource>,
    selectedSource: StreamSource?,
    sourceHealth: Map<String, SourceHealth>,
    unavailableCount: Int,
    showUnavailable: Boolean,
    onShowUnavailableChange: (Boolean) -> Unit,
    onSourceSelect: (StreamSource) -> Unit,
    onDownloadSource: ((StreamSource) -> Unit)? = null,
    onDismiss: () -> Unit
) {
    var selectedResFilter by remember { mutableStateOf("All") }

    val filteredSources = remember(sources, selectedResFilter) {
        if (selectedResFilter == "All") sources
        else sources.filter { s ->
            when (selectedResFilter) {
                "4K" -> s.is4K || s.quality == "4K" || s.quality == "2160P" || s.serverName.contains("4K", true) || s.serverName.contains("2160p", true)
                "1080P" -> s.quality == "1080P" || s.serverName.contains("1080p", true)
                "720P" -> s.quality == "720P" || s.serverName.contains("720p", true)
                "480P" -> s.quality == "480P" || s.serverName.contains("480p", true) || s.serverName.contains("360p", true)
                else -> true
            }
        }
    }

    PlayerSidePanel(onDismiss = onDismiss) {
        Column(modifier = Modifier.padding(16.dp)) {
            // Header Row
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = movieTitle,
                        style = MaterialTheme.typography.titleLarge,
                        fontWeight = FontWeight.Bold,
                        color = Color.White,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                    if (!episodeTitle.isNullOrBlank()) {
                        Text(
                            text = episodeTitle,
                            style = MaterialTheme.typography.bodySmall,
                            color = Color.White.copy(alpha = 0.7f)
                        )
                    }
                    Spacer(Modifier.height(6.dp))
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Surface(
                            shape = RoundedCornerShape(20.dp),
                            color = Color.White.copy(alpha = 0.12f)
                        ) {
                            Text(
                                text = "${sources.size} streams",
                                color = Color.White,
                                fontSize = 12.sp,
                                fontWeight = FontWeight.SemiBold,
                                modifier = Modifier.padding(horizontal = 10.dp, vertical = 4.dp)
                            )
                        }
                        if (unavailableCount > 0) {
                            TextButton(
                                onClick = { onShowUnavailableChange(!showUnavailable) },
                                contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp)
                            ) {
                                Text(
                                    if (showUnavailable) "Hide dead" else "+$unavailableCount dead",
                                    fontSize = 12.sp,
                                    color = MaterialTheme.colorScheme.primary
                                )
                            }
                        }
                    }
                }

                IconButton(onClick = onDismiss) {
                    Icon(Icons.Rounded.Close, contentDescription = "Close", tint = Color.White)
                }
            }

            Spacer(modifier = Modifier.height(14.dp))

            // Resolution Filter Chips Row
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState())
                    .padding(bottom = 12.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                val resFilters = listOf("All", "4K", "1080P", "720P", "480P")
                resFilters.forEach { res ->
                    val isSelected = res == selectedResFilter
                    val shape = RoundedCornerShape(20.dp)
                    Surface(
                        modifier = Modifier.tvClickable(
                            onClick = { selectedResFilter = res },
                            shape = shape
                        ),
                        shape = shape,
                        color = if (isSelected) Color.White else Color.White.copy(alpha = 0.12f)
                    ) {
                        Text(
                            text = res,
                            color = if (isSelected) Color.Black else Color.White,
                            fontWeight = FontWeight.Bold,
                            fontSize = 13.sp,
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)
                        )
                    }
                }
            }

            // Stream Cards List
            LazyColumn(
                modifier = Modifier.weight(1f, fill = false),
                verticalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                itemsIndexed(filteredSources) { index, source ->
                    val isSelected = source == selectedSource
                    val pName = when {
                        source.serverName.contains("Plavio", true) || source.sourceName.contains("Plavio", true) || source.url.contains("plavio", true) -> "PlavioHD"
                        source.serverName.contains("Pengu", true) || source.sourceName.contains("Pengu", true) || source.url.contains("pengu.uk", true) -> "PenguPlay"
                        source.serverName.contains("Torrentio", true) || source.sourceName.contains("Torrentio", true) || source.url.contains("torrentio", true) -> "Torrentio"
                        source.serverName.contains("KnightCrawler", true) || source.sourceName.contains("KnightCrawler", true) || source.url.contains("knightcrawler", true) -> "KnightCrawler"
                        source.serverName.contains("CyberFlix", true) || source.sourceName.contains("CyberFlix", true) || source.url.contains("cyberflix", true) -> "CyberFlix"
                        source.serverName.contains("Comet", true) || source.sourceName.contains("Comet", true) || source.url.contains("comet", true) -> "Comet"
                        source.serverName.contains("MediaFusion", true) || source.sourceName.contains("MediaFusion", true) || source.url.contains("mediafusion", true) -> "MediaFusion"
                        source.serverName.contains("Knaben", true) || source.sourceName.contains("Knaben", true) || source.url.contains("knaben", true) -> "Knaben"
                        source.serverName.contains("TorrentGalaxy", true) || source.sourceName.contains("TorrentGalaxy", true) || source.url.contains("torrentgalaxy", true) -> "TorrentGalaxy"
                        source.serverName.contains("1337x", true) || source.sourceName.contains("1337x", true) || source.url.contains("1337x", true) -> "1337x"
                        source.serverName.contains("YTS", true) || source.sourceName.contains("YTS", true) || source.url.contains("yts", true) -> "YTS"
                        source.sourceName.isNotBlank() && source.sourceName != "Stremio" -> source.sourceName
                        else -> "Stream Source"
                    }
                    val pColor = when (pName) {
                        "PlavioHD" -> Color(0xFF7B1FA2)
                        "PenguPlay" -> Color(0xFF3F51B5)
                        "Torrentio" -> Color(0xFF1565C0)
                        "KnightCrawler" -> Color(0xFFC62828)
                        "CyberFlix" -> Color(0xFFF57F17)
                        "Comet" -> Color(0xFFE65100)
                        "MediaFusion" -> Color(0xFF2E7D32)
                        "Knaben" -> Color(0xFF00838F)
                        "TorrentGalaxy" -> Color(0xFFD81B60)
                        "1337x" -> Color(0xFFEF6C00)
                        "YTS" -> Color(0xFF0097A7)
                        else -> MaterialTheme.colorScheme.primary
                    }

                    val domain = remember(source.url) {
                        runCatching {
                            if (source.url.startsWith("magnet:")) "magnet"
                            else java.net.URI(source.url).host?.removePrefix("www.")?.lowercase()
                        }.getOrNull()
                    }

                    val shape = RoundedCornerShape(14.dp)
                    Surface(
                        modifier = Modifier
                            .fillMaxWidth()
                            .tvClickable(
                                onClick = { onSourceSelect(source); onDismiss() },
                                shape = shape
                            ),
                        shape = shape,
                        color = if (isSelected) Color.White.copy(alpha = 0.2f) else Color.White.copy(alpha = 0.07f),
                        border = BorderStroke(
                            0.5.dp,
                            if (isSelected) MaterialTheme.colorScheme.primary else Color.White.copy(alpha = 0.12f)
                        )
                    ) {
                        Column(
                            modifier = Modifier.padding(14.dp),
                            verticalArrangement = Arrangement.spacedBy(6.dp)
                        ) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Text(
                                    text = source.serverName,
                                    color = Color.White,
                                    fontSize = 15.sp,
                                    fontWeight = FontWeight.Bold,
                                    maxLines = 2,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier.weight(1f)
                                )
                                if (isSelected) {
                                    Icon(
                                        Icons.Rounded.Check,
                                        contentDescription = "Playing",
                                        tint = MaterialTheme.colorScheme.primary,
                                        modifier = Modifier.size(20.dp).padding(start = 6.dp)
                                    )
                                }
                            }

                            source.fileName?.takeIf { it.isNotBlank() && !it.equals(source.serverName, true) }?.let { subDetail ->
                                Text(
                                    text = subDetail,
                                    color = Color.White.copy(alpha = 0.7f),
                                    fontSize = 12.sp,
                                    maxLines = 2,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }

                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier.padding(top = 2.dp)
                            ) {
                                Surface(shape = RoundedCornerShape(4.dp), color = pColor) {
                                    Text(pName, color = Color.White, fontSize = 10.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp))
                                }
                                val isRec = !source.isCam && (index < 3 || source.isDebridCached || source.is4K || source.isRemux || source.isDolbyVision || source.serverName.contains("Plavio", true) || source.serverName.contains("Pengu", true) || (source.seeders ?: 0) >= 10)
                                if (isRec) {
                                    Surface(shape = RoundedCornerShape(20.dp), color = Color(0xFF1B5E20), border = BorderStroke(1.dp, Color(0xFF4CAF50))) {
                                        Text("★ RECOMMENDED", color = Color(0xFF4CAF50), fontSize = 10.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp))
                                    }
                                }
                                    }
                                }
                                if (source.is4K) {
                                    Surface(shape = RoundedCornerShape(4.dp), color = Color(0xFFFFB300)) {
                                        Text("4K UHD", color = Color.Black, fontSize = 10.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp))
                                    }
                                }
                                if (source.isDolbyVision) {
                                    Surface(shape = RoundedCornerShape(4.dp), color = Color(0xFFD81B60)) {
                                        Text("DV", color = Color.White, fontSize = 10.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp))
                                    }
                                } else if (source.isHdr) {
                                    Surface(shape = RoundedCornerShape(4.dp), color = Color(0xFF8E24AA)) {
                                        Text("HDR", color = Color.White, fontSize = 10.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp))
                                    }
                                }
                                domain?.takeIf { it.isNotBlank() }?.let { dom ->
                                    Text("· $dom", color = Color.White.copy(alpha = 0.6f), fontSize = 11.sp)
                                }
                            }

                            Row(
                                modifier = Modifier.fillMaxWidth().padding(top = 2.dp),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                SourceHealthBadge(health = sourceHealth[source.url])
                                if (onDownloadSource != null) {
                                    TextButton(
                                        onClick = { onDownloadSource(source) },
                                        contentPadding = PaddingValues(horizontal = 10.dp, vertical = 2.dp)
                                    ) {
                                        Icon(Icons.Rounded.Download, contentDescription = "Download", modifier = Modifier.size(16.dp))
                                        Spacer(Modifier.width(4.dp))
                                        Text("Download", fontSize = 12.sp, fontWeight = FontWeight.Bold)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }