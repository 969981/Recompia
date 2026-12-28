package org.recompia.pkp

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat

/**
 * Keeps the running game alive while the player switches apps. A game in the background was the low-memory killer's first target: at
 * oom_score_adj 700 (cached) with ~6 GB (1 GB resident, 3.4 GB swap, 1.9 GB GPU buffers) lmkd killed the ":game" process 0.2-1.3 s
 * after it left the screen (Snapdragon 8 Gen 3, ApplicationExitInfo LOW_MEMORY). A foreground service in the same process lifts it to
 * the perceptible level. Started by GameActivity while it is on screen (background-start rules allow that), stopped when the game ends;
 * the ":game" process dies with the activity anyway.
 */
class GameService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val type = if (Build.VERSION.SDK_INT >= 34) ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE else 0
        runCatching { ServiceCompat.startForeground(this, NOTIFY_ID, notification(), type) }
            .onFailure { Log.w(Paths.TAG, "game service: no foreground start (${it.message}): the game may be closed in the background") }
            .onSuccess { Log.i(Paths.TAG, "game service: foreground while the game runs") }
        if (!gameRunning) stopSelf()   // a restart without a game; after startForeground, which Android insists on
        return START_NOT_STICKY
    }

    /**
     * The player swiped one of the app's cards away. With the game running (the card was the app's Home) the service stays. Android also
     * restarts a START_NOT_STICKY service, with its notification, to deliver this call when the process ended before taking it: then this
     * is a new process without a game, and the service ends here.
     */
    override fun onTaskRemoved(rootIntent: Intent?) {
        if (!gameRunning) stopSelf()
    }

    private fun notification(): Notification {
        val nm = getSystemService(NotificationManager::class.java)
        if (nm.getNotificationChannel(CHANNEL) == null)
            nm.createNotificationChannel(NotificationChannel(CHANNEL, getString(R.string.ui_notify_game_channel), NotificationManager.IMPORTANCE_LOW))
        // back to the game (GameActivity is singleInstance: the running one comes to the front)
        val back = PendingIntent.getActivity(this, 0, Intent(this, GameActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        return NotificationCompat.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ui_ic_notification)
            .setContentTitle(getString(R.string.ui_notify_game))
            .setContentText(getString(R.string.ui_notify_game_text))
            .setOngoing(true)
            .setSilent(true)
            .setContentIntent(back)
            .build()
    }

    companion object {
        private const val CHANNEL = "game"
        private const val NOTIFY_ID = 2

        /** GameActivity started the service in this process (UI thread only). False in a process Android made only to restart the service. */
        private var gameRunning = false

        fun start(ctx: Context) {
            gameRunning = true
            runCatching { ContextCompat.startForegroundService(ctx, Intent(ctx, GameService::class.java)) }
                .onFailure { Log.w(Paths.TAG, "game service: not started (${it.message})") }
        }

        fun stop(ctx: Context) {
            gameRunning = false
            runCatching { ctx.stopService(Intent(ctx, GameService::class.java)) }
        }
    }
}
