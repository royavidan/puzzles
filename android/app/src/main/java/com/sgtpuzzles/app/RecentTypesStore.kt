package com.sgtpuzzles.app

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

data class RecentType(
    val params: String,
    val label: String
)

/**
 * Persists up to 5 recently selected game types per puzzle in SharedPreferences
 * using LRU eviction (most recently used at index 0).
 */
object RecentTypesStore {
    private const val PREFS_NAME = "puzzles_recent_types"
    private const val MAX_RECENT = 5

    fun load(context: Context, gameName: String): List<RecentType> {
        val raw = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .getString(gameName, null) ?: return emptyList()
        return try {
            val arr = JSONArray(raw)
            val result = mutableListOf<RecentType>()
            for (i in 0 until arr.length()) {
                val obj = arr.optJSONObject(i) ?: continue
                val params = obj.optString("params", "")
                val label = obj.optString("label", "")
                if (params.isNotEmpty() && label.isNotEmpty()) {
                    result.add(RecentType(params, label))
                }
            }
            result.take(MAX_RECENT)
        } catch (_: Exception) {
            emptyList()
        }
    }

    fun record(context: Context, gameName: String, params: String, label: String) {
        if (params.isEmpty() || label.isEmpty()) return
        val updated = mutableListOf(RecentType(params, label))
        for (item in load(context, gameName)) {
            if (item.params != params) {
                updated.add(item)
            }
        }
        val trimmed = updated.take(MAX_RECENT)
        val arr = JSONArray()
        for (item in trimmed) {
            arr.put(JSONObject().apply {
                put("params", item.params)
                put("label", item.label)
            })
        }
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(gameName, arr.toString())
            .apply()
    }
}
