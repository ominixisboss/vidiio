package com.ominix.vidiio.ui.viewmodel

import android.util.Log
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.ominix.vidiio.data.model.Movie
import com.ominix.vidiio.data.repository.MovieRepository
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import retrofit2.HttpException
import java.io.IOException

sealed interface SearchUiState {
    data object Idle : SearchUiState
    data object Loading : SearchUiState
    data class Success(val results: List<Movie>) : SearchUiState
    data class Error(val message: String) : SearchUiState
}

class SearchViewModel(private val movieRepository: MovieRepository) : ViewModel() {

    private val _uiState = MutableStateFlow<SearchUiState>(SearchUiState.Idle)
    val uiState: StateFlow<SearchUiState> = _uiState.asStateFlow()

    private val _query = MutableStateFlow("")
    val query: StateFlow<String> = _query.asStateFlow()

    private var searchJob: Job? = null

    /** Type-to-search: wait for a short pause, then search the trimmed text. */
    fun onQueryChange(newQuery: String) {
        _query.value = newQuery
        searchJob?.cancel()
        val trimmed = newQuery.trim()
        if (trimmed.isEmpty()) {
            searchJob = null
            _uiState.value = SearchUiState.Idle
            return
        }
        // Keep non-empty old results on screen while typing, so the list does not flash the
        // loader. Anything else (an old empty result or an old error) belongs to the old
        // query: show the loader until the new search answers.
        val current = _uiState.value
        if (current !is SearchUiState.Success || current.results.isEmpty()) {
            _uiState.value = SearchUiState.Loading
        }
        searchJob = viewModelScope.launch {
            delay(SEARCH_DEBOUNCE_MS)
            runSearch(trimmed)
        }
    }

    /** Run a search now, without the typing delay (used when Search opens with a query). */
    fun search() {
        val trimmed = _query.value.trim()
        searchJob?.cancel()
        if (trimmed.isEmpty()) {
            searchJob = null
            _uiState.value = SearchUiState.Idle
            return
        }
        searchJob = viewModelScope.launch { runSearch(trimmed) }
    }

    private suspend fun runSearch(query: String) {
        // Keep old non-empty results on screen while the next search loads, so typing does
        // not flash the loader on every letter.
        val current = _uiState.value
        if (current !is SearchUiState.Success || current.results.isEmpty()) {
            _uiState.value = SearchUiState.Loading
        }
        try {
            val results = movieRepository.searchOrThrow(query)
            if (_query.value.trim() == query) _uiState.value = SearchUiState.Success(results)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (_query.value.trim() != query) return
            Log.w(TAG, "SearchViewModel search failed for \"$query\"", e)
            _uiState.value = SearchUiState.Error(searchErrorMessage(e))
        }
    }

    private fun searchErrorMessage(e: Exception): String = when (e) {
        is IOException -> "Could not reach the server. Check your connection and try again."
        is HttpException -> "Search failed (server error ${e.code()})."
        else -> e.message?.takeIf { it.isNotBlank() } ?: "Search failed. Try again."
    }
}

private const val TAG = "SearchViewModel"
private const val SEARCH_DEBOUNCE_MS = 300L
