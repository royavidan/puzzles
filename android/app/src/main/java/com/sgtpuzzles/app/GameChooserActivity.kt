package com.sgtpuzzles.app

import android.content.Intent
import android.os.Bundle
import android.text.Editable
import android.text.TextWatcher
import android.view.LayoutInflater
import android.view.Menu
import android.view.MenuItem
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.google.android.material.appbar.MaterialToolbar

class GameChooserActivity : AppCompatActivity() {

    private lateinit var allGames: List<GameInfo>
    private lateinit var adapter: GameAdapter

    override fun onCreate(savedInstanceState: Bundle?) {
        ThemeManager.applySavedTheme(this)
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_chooser)

        val toolbar = findViewById<MaterialToolbar>(R.id.toolbar)
        setSupportActionBar(toolbar)
        supportActionBar?.title = getString(R.string.app_name)

        allGames = NativeBridge.listGames()

        val recycler = findViewById<RecyclerView>(R.id.gamesRecycler)
        recycler.layoutManager = GridLayoutManager(this, 2)
        adapter = GameAdapter(allGames) { game ->
            val intent = Intent(this, PuzzleActivity::class.java).apply {
                putExtra(PuzzleActivity.EXTRA_GAME_INDEX, game.index)
                putExtra(PuzzleActivity.EXTRA_GAME_NAME, game.name)
            }
            startActivity(intent)
        }
        recycler.adapter = adapter

        val searchInput = findViewById<EditText>(R.id.searchInput)
        searchInput.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                val q = s?.toString()?.trim()?.lowercase().orEmpty()
                adapter.submit(
                    if (q.isEmpty()) allGames
                    else allGames.filter { it.name.lowercase().contains(q) }
                )
            }
            override fun afterTextChanged(s: Editable?) {}
        })
    }

    override fun onCreateOptionsMenu(menu: Menu): Boolean {
        menuInflater.inflate(R.menu.menu_chooser, menu)
        menu.findItem(R.id.action_dark_theme)?.isChecked = ThemeManager.isDarkTheme(this)
        return true
    }

    override fun onOptionsItemSelected(item: MenuItem): Boolean {
        if (item.itemId == R.id.action_dark_theme) {
            val next = !ThemeManager.isDarkTheme(this)
            ThemeManager.setDarkTheme(this, next)
            item.isChecked = next
            return true
        }
        return super.onOptionsItemSelected(item)
    }

    private class GameAdapter(
        private var items: List<GameInfo>,
        private val onClick: (GameInfo) -> Unit
    ) : RecyclerView.Adapter<GameAdapter.VH>() {

        class VH(view: View) : RecyclerView.ViewHolder(view) {
            val title: TextView = view.findViewById(R.id.gameTitle)
        }

        fun submit(newItems: List<GameInfo>) {
            items = newItems
            notifyDataSetChanged()
        }

        override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): VH {
            val v = LayoutInflater.from(parent.context).inflate(R.layout.item_game, parent, false)
            return VH(v)
        }

        override fun onBindViewHolder(holder: VH, position: Int) {
            val game = items[position]
            holder.title.text = game.name
            holder.itemView.setOnClickListener { onClick(game) }
        }

        override fun getItemCount(): Int = items.size
    }
}
