/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

/**
 * @file  app_projection_view.h
 * @brief Glue between the designer's full-screen projection view and the
 *        projection protocol layer: per-view area reporting, the carplay
 *        <-> full-screen toggle and the exit on session end.  The view itself
 *        is owned by the Designer export; this file adds the runtime contract
 *        the export cannot express.
 */

#ifndef _APP_PROJECTION_VIEW_H_
#define _APP_PROJECTION_VIEW_H_

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Toggle between the carplay view and the full-screen projection view.
 *
 * Entering only happens while frames are actually flowing (a session that is
 * merely open, or one whose stream stalled, has nothing to show full screen);
 * leaving always returns to the carplay view, which restores the windowed area
 * for the phone. Called from the carplay view's Menu short-press handler.
 */
void app_projection_view_toggle(void);

/**
 * @brief Leave the full-screen view when the projection session ended.
 *
 * The phone can abort (XFER_ABORT) or time out while the full-screen view is up,
 * which would otherwise leave a frozen last frame on screen with no owner.
 * Safe to call from any view: it only acts when the full-screen view is current.
 */
void app_projection_view_on_session_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* _APP_PROJECTION_VIEW_H_ */
