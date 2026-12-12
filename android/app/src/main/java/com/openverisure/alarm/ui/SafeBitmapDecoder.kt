package com.openverisure.alarm.ui

import android.graphics.Bitmap
import android.graphics.BitmapFactory

/**
 * Memory-safe JPEG/PNG decoder that inspects image bounds first to prevent OOM crashes
 * from oversized dimensions and downsamples to fit UI preview containers.
 */
object SafeBitmapDecoder {
    private const val MAX_SOURCE_DIMENSION = 4096
    private const val TARGET_MAX_DIMENSION = 1024

    fun decodeBounded(bytes: ByteArray): Bitmap? {
        if (bytes.isEmpty()) return null
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        val w = bounds.outWidth
        val h = bounds.outHeight
        if (w <= 0 || h <= 0 || w > MAX_SOURCE_DIMENSION || h > MAX_SOURCE_DIMENSION) {
            return null
        }

        var sample = 1
        while (w / sample > TARGET_MAX_DIMENSION || h / sample > TARGET_MAX_DIMENSION) {
            sample *= 2
        }

        val opts = BitmapFactory.Options().apply {
            inSampleSize = sample
            inPreferredConfig = Bitmap.Config.RGB_565
        }
        return try {
            BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)
        } catch (_: OutOfMemoryError) {
            null
        }
    }
}
