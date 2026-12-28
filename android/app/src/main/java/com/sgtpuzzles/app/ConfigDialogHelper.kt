package com.sgtpuzzles.app

import android.content.Context
import android.view.View
import android.widget.ArrayAdapter
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.materialswitch.MaterialSwitch

object ConfigDialogHelper {
    fun show(
        context: Context,
        bridge: NativeBridge,
        which: Int,
        onApplied: () -> Unit
    ) {
        val raw = bridge.getConfig(which)
        if (raw.isEmpty()) return

        val title = raw[0]
        val container = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            val pad = (16 * context.resources.displayMetrics.density).toInt()
            setPadding(pad, pad, pad, pad)
        }

        val getters = mutableListOf<() -> String>()

        for (i in 1 until raw.size) {
            val parts = raw[i].split('\t')
            when (parts.firstOrNull()) {
                "S" -> {
                    val label = parts.getOrNull(1) ?: ""
                    val value = parts.getOrNull(2) ?: ""
                    container.addView(TextView(context).apply { text = label })
                    val edit = EditText(context).apply { setText(value) }
                    container.addView(edit)
                    getters.add { edit.text.toString() }
                }
                "B" -> {
                    val label = parts.getOrNull(1) ?: ""
                    val checked = parts.getOrNull(2) == "1"
                    val sw = MaterialSwitch(context).apply {
                        text = label
                        isChecked = checked
                    }
                    container.addView(sw)
                    getters.add { if (sw.isChecked) "1" else "0" }
                }
                "C" -> {
                    val label = parts.getOrNull(1) ?: ""
                    val selected = parts.getOrNull(2)?.toIntOrNull() ?: 0
                    val choiceSpec = parts.getOrNull(3) ?: ""
                    val choices = if (choiceSpec.isNotEmpty()) {
                        choiceSpec.substring(1).split(choiceSpec[0])
                    } else {
                        emptyList()
                    }
                    container.addView(TextView(context).apply { text = label })
                    val spinner = Spinner(context).apply {
                        adapter = ArrayAdapter(
                            context,
                            android.R.layout.simple_spinner_dropdown_item,
                            choices
                        )
                        if (selected in choices.indices) setSelection(selected)
                    }
                    container.addView(spinner)
                    getters.add { spinner.selectedItemPosition.toString() }
                }
            }
        }

        val scroll = ScrollView(context).apply { addView(container) }

        MaterialAlertDialogBuilder(context)
            .setTitle(title)
            .setView(scroll)
            .setNegativeButton(android.R.string.cancel, null)
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val values = getters.map { it() }.toTypedArray()
                val err = bridge.applyConfig(which, values)
                if (err != null) {
                    MaterialAlertDialogBuilder(context)
                        .setTitle(title)
                        .setMessage(err)
                        .setPositiveButton(android.R.string.ok, null)
                        .show()
                } else {
                    onApplied()
                }
            }
            .show()
    }
}
