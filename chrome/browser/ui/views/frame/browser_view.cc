// Copyright 2012 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/views/frame/browser_view.h"

#include <stdint.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <utility>

#include "base/auto_reset.h"
#include "base/byte_size.h"
#include "base/check.h"
#include "base/check_deref.h"
#include "base/check_op.h"
#include "base/command_line.h"
#include "base/containers/flat_set.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/rtl.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/raw_ref.h"
#include "base/memory/ref_counted.h"
#include "base/memory/weak_ptr.h"
#include "base/metrics/histogram_functions.h"
#include "base/metrics/histogram_macros.h"
#include "base/metrics/user_metrics.h"
#include "base/notreached.h"
#include "base/scoped_observation.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/trace_event/trace_event.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/actor/ui/actor_overlay_web_view.h"
#include "chrome/browser/app_mode/app_mode_utils.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/browsing_data/browsing_data_important_sites_util.h"
#include "chrome/browser/desktop_to_mobile_promos/promos_utils.h"
#include "chrome/browser/devtools/devtools_ui_controller.h"
#include "chrome/browser/devtools/devtools_window.h"
#include "chrome/browser/enterprise/data_protection/data_protection_navigation_observer.h"
#include "chrome/browser/enterprise/data_protection/data_protection_overlay_view.h"
#include "chrome/browser/enterprise/isolated_mode/isolated_mode_settings_service_factory.h"
#include "chrome/browser/enterprise/watermark/settings.h"
#include "chrome/browser/extensions/browser_extension_window_controller.h"
#include "chrome/browser/extensions/extension_util.h"
#include "chrome/browser/feature_engagement/tracker_factory.h"
#include "chrome/browser/glic/public/features.h"
#include "chrome/browser/headless/headless_mode_util.h"
#include "chrome/browser/magican/theme/magican_composer_motion.h"
#include "chrome/browser/magican/theme/magican_frame_palette.h"
#include "chrome/browser/magican/theme/magican_motion.h"
#include "chrome/browser/magican/theme/magican_terminal_look.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/sessions/tab_restore_service_factory.h"
#include "chrome/browser/sharing_hub/sharing_hub_features.h"
#include "chrome/browser/signin/chrome_signin_helper.h"
#include "chrome/browser/sync/sync_service_factory.h"
#include "chrome/browser/themes/theme_properties.h"
#include "chrome/browser/themes/theme_service.h"
#include "chrome/browser/themes/theme_service_factory.h"
#include "chrome/browser/translate/chrome_translate_client.h"
#include "chrome/browser/ui/accelerator_table.h"
#include "chrome/browser/ui/actions/chrome_action_id.h"
#include "chrome/browser/ui/actions/chrome_action_properties.h"
#include "chrome/browser/ui/animation/browser_animation_controller.h"
#include "chrome/browser/ui/autofill/autofill_bubble_base.h"
#include "chrome/browser/ui/autofill/payments/save_card_ui.h"
#include "chrome/browser/ui/bookmarks/bookmark_bar_controller.h"
#include "chrome/browser/ui/bookmarks/bookmark_stats.h"
#include "chrome/browser/ui/bookmarks/controllers/bookmark_bar_ui_controller.h"
#include "chrome/browser/ui/browser_actions.h"
#include "chrome/browser/ui/browser_active_state_manager/browser_active_state_manager.h"
#include "chrome/browser/ui/browser_command_controller.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_element_identifiers.h"
#include "chrome/browser/ui/browser_init_state.h"
#include "chrome/browser/ui/browser_tabstrip.h"
#include "chrome/browser/ui/browser_window/public/browser_window_features.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/desktop_browser_window_capabilities.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/browser_window_state.h"
#include "chrome/browser/ui/browser_window_theme_observer.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/dialogs/browser_dialogs.h"
#include "chrome/browser/ui/exclusive_access/exclusive_access_bubble_type.h"
#include "chrome/browser/ui/exclusive_access/exclusive_access_context.h"
#include "chrome/browser/ui/exclusive_access/exclusive_access_manager.h"
#include "chrome/browser/ui/exclusive_access/fullscreen_tab_params.h"
#include "chrome/browser/ui/find_bar/find_bar.h"
#include "chrome/browser/ui/focus/browser_focus_controller.h"
#include "chrome/browser/ui/fullscreen/browser_window_fullscreen_controller.h"
#include "chrome/browser/ui/global_error/global_error.h"
#include "chrome/browser/ui/global_error/global_error_service.h"
#include "chrome/browser/ui/global_error/global_error_service_factory.h"
#include "chrome/browser/ui/layout_constants.h"
#include "chrome/browser/ui/location_bar/location_bar.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/omnibox/omnibox_next_features.h"
#include "chrome/browser/ui/omnibox/omnibox_popup_view.h"
#include "chrome/browser/ui/omnibox/omnibox_view.h"
#include "chrome/browser/ui/page_action/page_action_icon_type.h"
#include "chrome/browser/ui/performance_controls/tab_resource_usage_tab_helper.h"
#include "chrome/browser/ui/recently_audible_helper.h"
#include "chrome/browser/ui/sad_tab_helper.h"
#include "chrome/browser/ui/sharing_hub/sharing_hub_bubble_controller.h"
#include "chrome/browser/ui/sharing_hub/sharing_hub_bubble_view.h"
#include "chrome/browser/ui/side_panel/side_panel_action_callback.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_id.h"
#include "chrome/browser/ui/side_panel/side_panel_enums.h"
#include "chrome/browser/ui/side_panel/side_panel_registry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/alert/tab_alert_controller.h"
#include "chrome/browser/ui/tabs/features.h"
#include "chrome/browser/ui/tabs/organizer/organizer_panel_controller.h"
#include "chrome/browser/ui/tabs/organizer/organizer_panel_utils.h"
#include "chrome/browser/ui/tabs/public/tab_dialog_manager.h"
#include "chrome/browser/ui/tabs/public/tab_features.h"
#include "chrome/browser/ui/tabs/saved_tab_groups/collaboration_messaging_tab_data.h"
#include "chrome/browser/ui/tabs/tab_change_type.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_strip_api/tab_strip_service_feature.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_prefs.h"
#include "chrome/browser/ui/tabs/tab_style.h"
#include "chrome/browser/ui/tabs/tab_utils.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_metrics.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state.h"
#include "chrome/browser/ui/tabs/vertical_tab_strip_state_controller.h"
#include "chrome/browser/ui/toolbar/app_menu_model.h"
#include "chrome/browser/ui/toolbar/chrome_labs/chrome_labs_utils.h"
#include "chrome/browser/ui/toolbar/toolbar_pref_names.h"
#include "chrome/browser/ui/ui_controller_factory.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/browser/ui/unload_controller.h"
#include "chrome/browser/ui/user_education/browser_user_education_interface.h"
#include "chrome/browser/ui/view_ids.h"
#include "chrome/browser/ui/views/accessibility/accessibility_focus_highlight.h"
#include "chrome/browser/ui/views/accessibility/caret_browsing_dialog_delegate.h"
#include "chrome/browser/ui/views/animations/common_animation_values.h"
#include "chrome/browser/ui/views/animations/tab_strip_animations.h"
#include "chrome/browser/ui/views/autofill/autofill_bubble_handler_impl.h"
#include "chrome/browser/ui/views/bookmarks/bookmark_bar_view.h"
#include "chrome/browser/ui/views/bookmarks/bookmark_bubble_view.h"
#include "chrome/browser/ui/views/bookmarks/bookmark_page_action_controller.h"
#include "chrome/browser/ui/views/bubble_anchor_util_views.h"
#include "chrome/browser/ui/views/color_provider_browser_helper.h"
#include "chrome/browser/ui/views/download/download_in_progress_dialog_view.h"
#include "chrome/browser/ui/views/exclusive_access/exclusive_access_bubble_views.h"
#include "chrome/browser/ui/views/exclusive_access/exclusive_access_bubble_views_context.h"
#include "chrome/browser/ui/views/extensions/extension_keybinding_registry_views.h"
#include "chrome/browser/ui/views/extensions/extensions_toolbar_desktop.h"
#include "chrome/browser/ui/views/eye_dropper/eye_dropper.h"
#include "chrome/browser/ui/views/find_bar_host.h"
#include "chrome/browser/ui/views/find_bar_owner.h"
#include "chrome/browser/ui/views/frame/app_menu_button.h"
#include "chrome/browser/ui/views/frame/browser_frame_view.h"
#include "chrome/browser/ui/views/frame/browser_native_widget.h"
#include "chrome/browser/ui/views/frame/browser_widget.h"
#include "chrome/browser/ui/views/frame/contents_container_view.h"
#include "chrome/browser/ui/views/frame/contents_separator.h"
#include "chrome/browser/ui/views/frame/contents_web_view.h"
#include "chrome/browser/ui/views/frame/custom_floating_corner.h"
#include "chrome/browser/ui/views/frame/horizontal_tab_strip_region_view.h"
#include "chrome/browser/ui/views/frame/layout/browser_view_layout.h"
#include "chrome/browser/ui/views/frame/layout/browser_view_layout_delegate_impl.h"
#include "chrome/browser/ui/views/frame/left_loom_coordinator.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/ui/views/frame/installed_app_origin.h"
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/composer/composer_document.h"
#include "chrome/browser/magican/everyday_magic/em_profile_service.h"
#include "chrome/browser/magican/everyday_magic/em_tab_helper.h"
#include "chrome/browser/magican/menus/contextual_assist_control.h"
#include "chrome/browser/magican/menus/thread_ask_handler.h"
#include "chrome/browser/ui/read_anything/read_anything_entry_point_controller.h"
#include "chrome/browser/ui/views/frame/composer_bar_view.h"
#include "chrome/browser/ui/views/frame/magican_notifiers_view.h"
#include "chrome/browser/ui/views/frame/magican_selection_controls.h"
#include "chrome/browser/ui/views/side_panel/magican/magican_side_panel_coordinator.h"
#include "chrome/common/magican/composer.mojom.h"
#endif
#include "chrome/browser/ui/views/frame/left_loom_web_view.h"
#include "chrome/browser/ui/views/frame/main_background_region_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view.h"
#include "chrome/browser/ui/views/frame/multi_contents_view_delegate.h"
#include "chrome/browser/ui/views/frame/multi_contents_view_drop_target_controller.h"
#include "chrome/browser/ui/views/frame/multi_contents_view_mini_toolbar.h"
#include "chrome/browser/ui/views/frame/rail_hover_dwell.h"
#include "chrome/browser/ui/views/frame/safe_invoke/safe_invoke.h"
#include "chrome/browser/ui/views/frame/scrim_view.h"
#include "chrome/browser/ui/views/frame/shadow_overlay_view.h"
#include "chrome/browser/ui/views/frame/tab_modal_dialog_host.h"
#include "chrome/browser/ui/views/frame/tab_strip_region_view.h"
#include "chrome/browser/ui/views/frame/top_container_view.h"
#include "chrome/browser/ui/views/frame/top_controls_slide_controller.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_background_blur_backdrop.h"
#include "chrome/browser/ui/views/frame/vertical_tab_strip_region_view.h"
#include "chrome/browser/ui/views/frame/web_contents_close_handler.h"
#include "chrome/browser/ui/views/fullscreen_control/fullscreen_control_host.h"
#include "chrome/browser/ui/views/glic/glic_button_interface.h"
#include "chrome/browser/ui/views/global_media_controls/media_toolbar_button_view.h"
#include "chrome/browser/ui/views/hats/hats_next_web_dialog.h"
#include "chrome/browser/ui/views/incognito_clear_browsing_data_dialog.h"
#include "chrome/browser/ui/views/incognito_clear_browsing_data_dialog_coordinator.h"
#include "chrome/browser/ui/views/infobars/infobar_container_view.h"
#include "chrome/browser/ui/views/intent_picker_bubble_view.h"
#include "chrome/browser/ui/views/interaction/browser_elements_views.h"
#include "chrome/browser/ui/views/interaction/browser_elements_views_impl.h"
#include "chrome/browser/ui/views/location_bar/doors_host.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/ui/views/location_bar/composer_go_chrome.h"
#endif
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"
#include "chrome/browser/ui/views/location_bar/magican_link_view.h"
#include "chrome/browser/ui/views/new_tab_footer/footer_web_view.h"
#include "chrome/browser/ui/views/omnibox/omnibox_popup_closer.h"
#include "chrome/browser/ui/views/omnibox/omnibox_popup_view_browser_view.h"
#include "chrome/browser/ui/views/omnibox/omnibox_view_views.h"
#include "chrome/browser/ui/views/page_action/page_action_view.h"
#include "chrome/browser/ui/views/permissions/chip/permission_dashboard_view.h"
#include "chrome/browser/ui/views/profiles/avatar_toolbar_button.h"
#if BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/linux_workspace_window_session.h"
#include "chrome/browser/magican/theme/magican_theme_document.h"
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/browser/magican/startup/vibedev_terminal_focus.h"
#endif
#if BUILDFLAG(IS_MAC)
#include "chrome/browser/magican/helpers/desktop_duties.h"
#include "chrome/browser/magican/startup/startup_session.h"
#include "chrome/browser/magican/startup/workspace_menu_document.h"
#include "chrome/browser/magican/startup/workspace_session.h"
#include "chrome/browser/magican/theme/magican_theme_document.h"
#include "chrome/browser/magican/theme/magican_theme_preview.h"
#include "chrome/browser/ui/views/profiles/magican_workspace_switcher.h"
#include "content/public/browser/site_instance.h"
#endif
#include "chrome/browser/ui/views/profiles/profile_menu_coordinator.h"
#include "chrome/browser/ui/views/send_tab_to_self/send_tab_to_self_bubble_view.h"
#include "chrome/browser/ui/views/send_tab_to_self/send_tab_to_self_device_picker_bubble_view.h"
#include "chrome/browser/ui/views/send_tab_to_self/send_tab_to_self_promo_bubble_view.h"
#include "chrome/browser/ui/views/sharing/sharing_dialog_view.h"
#include "chrome/browser/ui/views/sharing_hub/screenshot/screenshot_captured_bubble.h"
#include "chrome/browser/ui/views/sharing_hub/sharing_hub_bubble_view_impl.h"
#include "chrome/browser/ui/views/side_panel/side_panel.h"
#include "chrome/browser/ui/views/side_panel/side_panel_animation_content_view.h"
#include "chrome/browser/ui/views/side_panel/side_panel_coordinator.h"
#include "chrome/browser/ui/views/status_bubble_views.h"
#include "chrome/browser/ui/views/tab_contents/chrome_web_contents_view_focus_helper.h"
#include "chrome/browser/ui/views/tab_search_bubble_host.h"
#include "chrome/browser/ui/views/tabs/browser_tab_strip_controller.h"
#include "chrome/browser/ui/views/tabs/common/tab_view.h"
#include "chrome/browser/ui/views/tabs/dragging/tab_drag_controller.h"
#include "chrome/browser/ui/views/tabs/new_tab_button.h"
#include "chrome/browser/ui/views/tabs/organizer/organizer_panel_view.h"
#include "chrome/browser/ui/views/tabs/organizer/organizer_tray_view.h"
#include "chrome/browser/ui/views/tabs/shared/tab_strip_combo_button.h"
#include "chrome/browser/ui/views/tabs/shared/tab_strip_flat_edge_button.h"
#include "chrome/browser/ui/views/tabs/tab.h"
#include "chrome/browser/ui/views/tabs/tab/tab_accessibility.h"
#include "chrome/browser/ui/views/tabs/tab_group_header.h"
#include "chrome/browser/ui/views/tabs/tab_strip.h"
#include "chrome/browser/ui/views/tabs/vertical/vertical_tab_strip_top_container.h"
#include "chrome/browser/ui/views/tabs/tab_overview_host.h"
#include "chrome/browser/ui/views/theme_copying_widget.h"
#include "chrome/browser/ui/views/toolbar/app_menu_control.h"
#include "chrome/browser/ui/views/toolbar/avatar_toolbar_button_interface.h"
#include "chrome/browser/ui/views/toolbar/browser_app_menu_button.h"
#include "chrome/browser/ui/views/toolbar/chrome_labs/chrome_labs_coordinator.h"
#include "chrome/browser/ui/views/toolbar/pinned_toolbar_actions_container.h"
#include "chrome/browser/ui/views/toolbar/reload_control.h"
#include "chrome/browser/ui/views/toolbar/toolbar_view.h"
#include "chrome/browser/ui/views/translate/translate_bubble_controller.h"
#include "chrome/browser/ui/views/translate/translate_bubble_view.h"
#include "chrome/browser/ui/views/update_recommended_message_box.h"
#include "chrome/browser/ui/views/user_education/browser_user_education_service.h"
#include "chrome/browser/ui/views/web_apps/frame_toolbar/web_app_frame_toolbar_view.h"
#include "chrome/browser/ui/waap/initial_web_ui_manager.h"
#include "chrome/browser/ui/waap/initial_webui_window_metrics_manager.h"
#include "chrome/browser/ui/web_applications/app_browser_controller.h"
#include "chrome/browser/ui/webui/top_chrome/webui_contents_preload_manager.h"
#include "chrome/browser/ui/window_feature_controller/window_feature_controller.h"
#include "chrome/browser/ui/window_metadata/window_metadata_controller.h"
#include "chrome/browser/ui/window_sizer/window_sizer.h"
#include "chrome/browser/ui/zoom/browser_window_zoom_observer.h"
#include "chrome/browser/user_education/user_education_service.h"
#include "chrome/browser/user_education/user_education_service_factory.h"
#include "chrome/common/channel_info.h"
#include "chrome/common/chrome_switches.h"
#include "chrome/common/magican_features.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
#include "chrome/common/magican/notifiers.mojom.h"
#endif
#include "chrome/common/magican_ui_origin.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/url_constants.h"
#include "chrome/grit/branded_strings.h"
#include "chrome/grit/generated_resources.h"
#include "chrome/grit/theme_resources.h"
#include "components/autofill/core/common/autofill_payments_features.h"
#include "components/collaboration/public/messaging/message.h"
#include "components/enterprise/buildflags/buildflags.h"
#include "components/feature_engagement/public/event_constants.h"
#include "components/feature_engagement/public/feature_constants.h"
#include "components/feature_engagement/public/tracker.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "components/javascript_dialogs/app_modal_dialog_controller.h"
#include "components/javascript_dialogs/app_modal_dialog_queue.h"
#include "components/javascript_dialogs/app_modal_dialog_view.h"
#include "components/performance_manager/public/features.h"
#include "components/permissions/permission_request_manager.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "components/reading_list/core/reading_list_pref_names.h"
#include "components/safe_browsing/core/browser/password_protection/metrics_util.h"
#include "components/saved_tab_groups/public/features.h"
#include "components/search/ntp_features.h"
#include "components/sessions/core/tab_restore_service.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/startup_metric_utils/browser/startup_metric_utils.h"
#include "components/sync/service/sync_service.h"
#include "components/tabs/public/split_tab_data.h"
#include "components/tabs/public/tab_alert.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "components/translate/core/browser/language_state.h"
#include "components/translate/core/browser/translate_manager.h"
#include "components/user_education/common/feature_promo/feature_promo_handle.h"
#include "components/user_education/common/feature_promo/feature_promo_result.h"
#include "components/user_education/common/help_bubble/help_bubble_factory_registry.h"
#include "components/user_education/common/new_badge/new_badge_controller.h"
#include "components/user_education/common/user_education_features.h"
#include "components/user_education/views/help_bubble_view.h"
#include "components/version_info/channel.h"
#include "components/web_modal/web_contents_modal_dialog_manager.h"
#include "content/public/browser/browser_accessibility_state.h"
#include "content/public/browser/desktop_capture_pip_utils.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/keyboard_event_processing_result.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/permission_controller.h"
#include "content/public/browser/permission_descriptor_util.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_view_host.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/weak_document_ptr.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/content_features.h"
#include "content/public/common/content_switches.h"
#include "content/public/common/drop_data.h"
#include "extensions/common/command.h"
#include "media/capture/capture_switches.h"
#include "third_party/blink/public/common/features.h"
#include "third_party/blink/public/common/permissions/permission_utils.h"
#include "ui/accessibility/ax_enums.mojom-shared.h"
#include "ui/accessibility/ax_node_data.h"
#include "ui/accessibility/platform/assistive_tech.h"
#include "ui/accessibility/platform/ax_mode_observer.h"
#include "ui/accessibility/platform/ax_platform.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/dragdrop/os_exchange_data.h"
#include "ui/base/hit_test.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/mojom/window_show_state.mojom.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/base/text/bytes_formatting.h"
#include "ui/base/theme_provider.h"
#include "ui/base/ui_base_features.h"
#include "ui/base/window_open_disposition.h"
#include "ui/base/window_open_disposition_utils.h"
#include "ui/color/color_id.h"
#include "ui/compositor/compositor.h"
#include "ui/compositor/compositor_observer.h"
#include "ui/compositor/debug_utils.h"
#include "ui/compositor/layer.h"
#include "ui/compositor/layer_animator.h"
#include "ui/compositor/paint_recorder.h"
#include "ui/content_accelerators/accelerator_util.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/display/types/display_constants.h"
#include "ui/events/event.h"
#include "ui/events/event_constants.h"
#include "ui/events/event_utils.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/animation_delegate.h"
#include "ui/gfx/animation/animation_runner.h"
#include "ui/gfx/animation/linear_animation.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/cubic_bezier.h"
#include "ui/gfx/geometry/outsets.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/scoped_canvas.h"
#include "ui/gfx/scrollbar_size.h"
#include "ui/gfx/text_elider.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/accessibility/view_accessibility_utils.h"
#include "ui/views/animation/animation_builder.h"
#include "ui/views/animation/compositor_animation_runner.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/menu_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_controller.h"
#include "ui/views/controls/native/native_view_host.h"
#include "ui/views/controls/resize_area.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/webview/webview.h"
#include "ui/views/event_monitor.h"
#include "ui/views/interaction/element_tracker_views.h"
#include "ui/views/interaction/view_subregion_anchor.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/layout/fill_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_tracker.h"
#include "ui/views/view_utils.h"
#include "ui/views/views_features.h"
#include "ui/views/widget/native_widget.h"
#include "ui/views/widget/root_view.h"
#include "ui/views/widget/sublevel_manager.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/dialog_delegate.h"
#include "ui/views/window/hit_test_utils.h"
#include "url/origin.h"

#if BUILDFLAG(IS_CHROMEOS)
#include "ash/constants/ash_switches.h"
#include "ash/public/cpp/accelerators.h"
#include "ash/public/cpp/metrics_util.h"
#include "ash/wm/window_properties.h"
#include "chrome/browser/ash/boca/on_task/on_task_locked_controller.h"
#include "chrome/browser/ui/chromeos/locked_state/locked_state_controller.h"
#include "chrome/browser/ui/views/frame/browser_frame_view_chromeos.h"
#include "chrome/browser/ui/views/frame/immersive_mode_controller_chromeos.h"
#include "chrome/browser/ui/views/frame/top_controls_slide_controller_chromeos.h"
#include "chrome/common/chrome_features.h"
#include "chrome/grit/chrome_unscaled_resources.h"
#include "chromeos/components/mgs/managed_guest_session_utils.h"
#include "chromeos/ui/base/window_properties.h"
#include "chromeos/ui/frame/caption_buttons/frame_caption_button_container_view.h"
#include "chromeos/ui/frame/caption_buttons/frame_size_button.h"
#include "chromeos/ui/wm/desks/desks_helper.h"
#include "ui/compositor/compositor_metrics_tracker.h"
#else
#include "chrome/browser/ui/signin/signin_view_controller.h"
#include "chrome/browser/ui/views/download/bubble/download_toolbar_ui_controller.h"
#endif  // BUILDFLAG(IS_CHROMEOS)

#if BUILDFLAG(IS_MAC)
#include "chrome/browser/global_keyboard_shortcuts_mac.h"
#include "chrome/browser/ui/fullscreen_util_mac.h"
#include "chrome/browser/ui/views/frame/immersive_mode_overlay_views_mac.h"
#include "components/remote_cocoa/app_shim/application_bridge.h"
#include "components/remote_cocoa/browser/application_host.h"
#endif

#if defined(USE_AURA)
#include "chrome/browser/ui/views/theme_profile_key.h"
#include "ui/aura/client/window_parenting_client.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#endif

#if BUILDFLAG(IS_WIN)
#include "chrome/browser/taskbar/taskbar_decorator_win.h"
#include "chrome/browser/win/jumplist.h"
#include "chrome/browser/win/jumplist_factory.h"
#include "ui/gfx/color_palette.h"
#include "ui/gfx/win/hwnd_util.h"
#include "ui/native_theme/native_theme_win.h"
#include "ui/views/win/scoped_fullscreen_visibility.h"

// To avoid conflicts with the macro from the Windows SDK...
#undef LoadAccelerators
#endif

using base::UserMetricsAction;
using content::WebContents;
using input::NativeWebKeyboardEvent;
using web_modal::WebContentsModalDialogHost;

#if BUILDFLAG(IS_MAC)
class MagicanTapeSheetPaintObserver : public content::WebContentsObserver {
 public:
  MagicanTapeSheetPaintObserver(content::WebContents* contents,
                                base::OnceClosure on_first_paint)
      : content::WebContentsObserver(contents),
        on_first_paint_(std::move(on_first_paint)) {}

  void DidFirstVisuallyNonEmptyPaint() override {
    if (on_first_paint_) {
      std::move(on_first_paint_).Run();
    }
  }

 private:
  base::OnceClosure on_first_paint_;
};
#endif

namespace {

// The visible height of the shadow above the tabs. Clicks in this area are
// treated as clicks to the frame, rather than clicks to the tab.
const int kTabShadowSize = 2;

#if BUILDFLAG(IS_CHROMEOS)
// UMA histograms that record animation smoothness for tab loading animation.
constexpr char kTabLoadingSmoothnessHistogramName[] =
    "Chrome.Tabs.AnimationSmoothness.TabLoading";

void RecordTabLoadingSmoothness(int smoothness) {
  UMA_HISTOGRAM_PERCENTAGE(kTabLoadingSmoothnessHistogramName, smoothness);
}
#endif

// See SetDisableRevealerDelayForTesting().
bool g_disable_revealer_delay_for_testing = false;

#if DCHECK_IS_ON()

std::string FocusListToString(views::View* view) {
  std::ostringstream result;
  base::flat_set<views::View*> seen_views;

  while (view) {
    if (seen_views.contains(view)) {
      result << "*CYCLE TO " << view->GetClassName() << "*";
      break;
    }
    seen_views.insert(view);
    result << view->GetClassName() << " ";

    view = view->GetNextFocusableView();
  }

  return result.str();
}

void CheckFocusListForCycles(views::View* const start_view) {
  views::View* view = start_view;

  base::flat_set<views::View*> seen_views;

  while (view) {
    DCHECK(!seen_views.contains(view)) << FocusListToString(start_view);
    seen_views.insert(view);

    views::View* next_view = view->GetNextFocusableView();
    if (next_view) {
      DCHECK_EQ(view, next_view->GetPreviousFocusableView())
          << view->GetClassName();
    }

    view = next_view;
  }
}

#endif  // DCHECK_IS_ON()

bool GetGestureCommand(ui::GestureEvent* event, int* command) {
  CHECK(command, base::NotFatalUntil::M162);
  *command = 0;
#if BUILDFLAG(IS_MAC)
  if (event->details().type() == ui::EventType::kGestureSwipe) {
    if (event->details().swipe_left()) {
      *command = IDC_BACK;
      return true;
    } else if (event->details().swipe_right()) {
      *command = IDC_FORWARD;
      return true;
    }
  }
#endif  // BUILDFLAG(IS_MAC)
  return false;
}

bool WidgetHasChildModalDialog(views::Widget* parent_widget) {
  views::Widget::Widgets widgets =
      views::Widget::GetAllChildWidgets(parent_widget->GetNativeView());
  for (views::Widget* widget : widgets) {
    if (widget == parent_widget) {
      continue;
    }
    if (widget->IsModal()) {
      return true;
    }
  }
  return false;
}

#if BUILDFLAG(IS_CHROMEOS)
// Returns whether immmersive fullscreen should replace fullscreen. This
// should only occur for "browser-fullscreen" for tabbed-typed windows (not
// for tab-fullscreen and not for app/popup type windows).
bool ShouldUseImmersiveFullscreenForUrl(ExclusiveAccessBubbleType type) {
  // Kiosk mode needs the whole screen.
  if (IsRunningInAppMode()) {
    return false;
  }
  // An empty URL signifies browser fullscreen. Immersive is used for browser
  // fullscreen only.
  return type ==
         EXCLUSIVE_ACCESS_BUBBLE_TYPE_BROWSER_FULLSCREEN_EXIT_INSTRUCTION;
}
#endif

// Overlay view that owns TopContainerView in some cases (such as during
// immersive fullscreen reveal).
class TopContainerOverlayView : public views::View {
  METADATA_HEADER(TopContainerOverlayView, views::View)

 public:
  explicit TopContainerOverlayView(base::WeakPtr<BrowserView> browser_view)
      : browser_view_(std::move(browser_view)) {}
  ~TopContainerOverlayView() override = default;

  void ChildPreferredSizeChanged(views::View* child) override {
    // When a child of BrowserView changes its preferred size, it
    // invalidates the BrowserView's layout as well. When a child is
    // reparented under this overlay view, this doesn't happen since the
    // overlay view is owned by NonClientView.
    //
    // BrowserView's layout logic still applies in this case. To ensure
    // it is used, we must invalidate BrowserView's layout.
    if (browser_view_) {
      browser_view_->InvalidateLayout();
    }
  }

 private:
  // The BrowserView this overlay is created for. WeakPtr is used since
  // this view is held in a different hierarchy.
  base::WeakPtr<BrowserView> browser_view_;
};

BEGIN_METADATA(TopContainerOverlayView)
END_METADATA

// A view targeter for the overlay view, which makes sure the overlay view
// itself is never a target for events, but its children (i.e. top_container)
// may be.
class OverlayViewTargeterDelegate : public views::ViewTargeterDelegate {
 public:
  OverlayViewTargeterDelegate() = default;
  OverlayViewTargeterDelegate(const OverlayViewTargeterDelegate&) = delete;
  OverlayViewTargeterDelegate& operator=(const OverlayViewTargeterDelegate&) =
      delete;
  ~OverlayViewTargeterDelegate() override = default;

  bool DoesIntersectRect(const views::View* target,
                         const gfx::Rect& rect) const override {
    const auto& children = target->children();
    const auto hits_child = [target, rect](const views::View* child) {
      gfx::RectF child_rect(rect);
      views::View::ConvertRectToTarget(target, child, &child_rect);
      return child->HitTestRect(gfx::ToEnclosingRect(child_rect));
    };
    return std::ranges::any_of(children, hits_child);
  }
};

bool ShouldShowWindowIcon(const BrowserWindowInterface* browser,
                          bool app_uses_window_controls_overlay,
                          bool app_uses_tabbed) {
#if BUILDFLAG(IS_CHROMEOS)
  // For Chrome OS only, trusted windows (apps and settings) do not show a
  // window icon, crbug.com/40175496. Child windows (i.e. popups) do show an
  // icon.
  if (WindowFeatureController::From(browser)->IsTrustedSource() ||
      app_uses_window_controls_overlay) {
    return false;
  }
#else
  if (app_uses_tabbed) {
    return false;
  }
#endif
  return WindowFeatureController::From(browser)->SupportsWindowFeature(
      WindowFeatureController::WindowFeature::kFeatureTitleBar);
}

#if BUILDFLAG(IS_MAC)

void GetAnyTabAudioStates(const BrowserWindowInterface* browser,
                          bool* any_tab_playing_audio,
                          bool* any_tab_playing_muted_audio) {
  const TabStripModel* model = browser->GetTabStripModel();
  for (int i = 0; i < model->count(); i++) {
    auto* contents = model->GetWebContentsAt(i);
    auto* helper = RecentlyAudibleHelper::FromWebContents(contents);
    if (helper && helper->WasRecentlyAudible()) {
      if (contents->IsAudioMuted()) {
        *any_tab_playing_muted_audio = true;
      } else {
        *any_tab_playing_audio = true;
      }
    }
  }
}

#else  // BUILDFLAG(IS_MAC)

// Calls |method| which is either WebContents::Cut, ::Copy, or ::Paste on
// the given WebContents, returning true if it consumed the event.
bool DoCutCopyPasteForWebContents(content::WebContents* contents,
                                  void (content::WebContents::*method)()) {
  // It's possible for a non-null WebContents to have a null RWHV if it's
  // crashed or otherwise been killed.
  content::RenderWidgetHostView* rwhv = contents->GetRenderWidgetHostView();
  if (!rwhv || !rwhv->HasFocus()) {
    return false;
  }
  // Calling |method| rather than using a fake key event is important since a
  // fake event might be consumed by the web content.
  (contents->*method)();
  return true;
}

#endif  // BUILDFLAG(IS_MAC)

// Combines View::ConvertPointToTarget and View::HitTest for a given |point|.
// Converts |point| from |src| to |dst| and hit tests it against |dst|. The
// converted |point| can then be retrieved and used for additional tests.
bool ConvertedHitTest(views::View* src, views::View* dst, gfx::Point* point) {
  CHECK(src, base::NotFatalUntil::M162);
  CHECK(dst, base::NotFatalUntil::M162);
  CHECK(point, base::NotFatalUntil::M162);
  views::View::ConvertPointToTarget(src, dst, point);
  return dst->HitTestPoint(*point);
}

}  // namespace

// Keeps transient rail gestures outside the page and dock state.
class BrowserView::LeftLoomInput : public ui::EventObserver,
                                   public gfx::AnimationDelegate {
 public:
  explicit LeftLoomInput(BrowserView& view)
      : view_(view),
        monitor_(views::EventMonitor::CreateWindowMonitor(
            this,
            view.GetNativeWindow(),
            {ui::EventType::kMouseMoved, ui::EventType::kMouseEntered,
             ui::EventType::kMouseExited, ui::EventType::kMousePressed,
             ui::EventType::kMouseDragged})) {
    peek_motion_.SetTweenType(browser_animations::kFlyoutTween);
  }

  void AnimateDockFrom(int previous_width, bool opening) {
    dock_start_width_ =
        std::max(previous_width, magican::LeftLoomCoordinator::kFoldedWidth);
    dock_motion_.Reset();
    const base::TimeDelta duration =
        view_->LeftRailAnimationDuration(/*peek=*/false)
            .value_or(base::TimeDelta());
    if (!opening && view_->left_loom_rail_ &&
        view_->left_loom_rail_->layer()) {
      view_->left_loom_rail_->layer()->GetAnimator()->AbortAllAnimations();
      view_->left_loom_rail_->layer()->SetOpacity(1.f);
    }
    if (opening && view_->left_loom_rail_) {
      namespace motion = magican::motion;
      auto* rail = view_->left_loom_rail_.get();
      const auto level =
          motion::MotionLevelFor(view_->GetProfile()->GetPrefs());
      const auto assembly_delay =
          motion::PanelAssemblyDelay(level, /*premium=*/false);
      if (!rail->layer()) {
        rail->SetPaintToLayer();
        rail->layer()->SetFillsBoundsOpaquely(false);
      }
      rail->layer()->GetAnimator()->AbortAllAnimations();
      if (assembly_delay.is_zero() || duration <= assembly_delay) {
        rail->layer()->SetOpacity(1.f);
      } else {
        rail->layer()->SetOpacity(0.f);
        views::AnimationBuilder content;
        content.Once()
            .SetDuration(assembly_delay)
            .SetOpacity(rail, 0.f)
            .Then()
            .SetDuration(duration - assembly_delay)
            .SetOpacity(rail, 1.f, gfx::Tween::EASE_OUT_3);
      }
    }
    dock_motion_.SetSlideDuration(duration);
    view_->left_loom_coordinator_->SetDockProgress(
        dock_start_width_, duration.is_zero() ? 1.0 : 0.0);
    if (!duration.is_zero()) {
      dock_motion_.Show();
    }
  }

  void UpdateMotion(magican::LeftLoomCoordinator::Motion motion) {
    view_->left_loom_coordinator_->SetMotion(motion);
    if (motion == magican::LeftLoomCoordinator::Motion::kStill) {
      const double target =
          view_->left_loom_coordinator_->IsLoomPeeking() ? 1.0 : 0.0;
      peek_motion_.Reset(target);
      dock_motion_.Reset(1.0);
      view_->left_loom_coordinator_->SetPeekProgress(target);
      view_->left_loom_coordinator_->SetDockProgress(dock_start_width_, 1.0);
      if (target == 0.0 && tabs_lock_held_for_loom_) {
        tabs_lock_.reset();
        tabs_lock_held_for_loom_ = false;
      }
      BrowserAnimationController::From(view_->browser())
          ->Reset(TabStripAnimations::kVerticalTabStrip);
      view_->InvalidateLayout();
    }
  }

  void RememberPeekFocus() {
    focus_before_peek_.SetView(view_->GetFocusManager()->GetFocusedView());
  }

  bool OpenLoomPeek(bool allow_unreserved = false) {
    const auto& rail = *view_->left_loom_rail_;
    if ((!rail.GetVisible() && !allow_unreserved) ||
        (rail.GetVisible() &&
         rail.width() != magican::LeftLoomCoordinator::kFoldedWidth) ||
        view_->left_loom_coordinator_->IsThreadOnLeft()) {
      return false;
    }
    if (auto* tabs = view_->vertical_tab_strip_region_view_.get();
        tabs && tabs->GetVisible()) {
      tabs->DismissHoverForCompanionRail();
      tabs_lock_ =
          tabs->GetExpandOnHoverLock(ExpandOnHoverLockType::kForceCollapse);
      tabs_lock_held_for_loom_ = true;
    }
    RememberPeekFocus();
    SetPeek(true);
    return true;
  }

  bool Dismiss(bool restore_focus, bool for_dock_change = false) {
    StopDwell();
    const bool loom_peeking = view_->left_loom_coordinator_->IsLoomPeeking();
    auto* tabs = view_->vertical_tab_strip_region_view_.get();
    const bool tabs_peeking = tabs && tabs->IsExpandedOnHover();
    const auto* focused = view_->GetFocusManager()->GetFocusedView();
    const bool restore_peek_focus =
        restore_focus &&
        ((loom_peeking && view_->left_loom_rail_->Contains(focused)) ||
         (tabs_peeking && tabs->Contains(focused)));
    if (loom_peeking || (for_dock_change && peek_motion_.is_animating())) {
      SetPeek(false, for_dock_change);
      suppress_loom_ = true;
    }
    // Keep tabs folded until the Loom exit completes, or until the pointer
    // leaves the tabs after explicitly dismissing their native preview.
    if (tabs_peeking && !tabs_lock_) {
      tabs_lock_ =
          tabs->GetExpandOnHoverLock(ExpandOnHoverLockType::kForceCollapse);
    } else if (tabs_lock_held_for_loom_ && !peek_motion_.is_animating()) {
      tabs_lock_.reset();
      tabs_lock_held_for_loom_ = false;
    }
    if (restore_peek_focus) {
      if (auto* previous = focus_before_peek_.view();
          previous && previous->IsDrawn()) {
        previous->RequestFocus();
      } else if (auto* page = view_->GetActiveContentsWebView()) {
        page->RequestFocus();
      }
    }
    focus_before_peek_.SetView(nullptr);
    return loom_peeking || tabs_peeking;
  }

  void OnEvent(const ui::Event& event) override {
    if (event.flags() & ui::EF_IS_SYNTHESIZED) {
      return;
    }
    OnPointerEvent(event.type(),
                   display::Screen::Get()->GetCursorScreenPoint());
  }

  void OnPointerEvent(ui::EventType type, const gfx::Point& point) {
    if (!view_->left_loom_coordinator_->loom_available()) {
      return;
    }
    auto* loom = view_->left_loom_rail_.get();
    auto* tabs = view_->vertical_tab_strip_region_view_.get();
    const bool inside_tabs =
        tabs && tabs->GetVisible() && tabs->GetBoundsInScreen().Contains(point);
    const bool inside_loom = loom->GetVisible() && !inside_tabs &&
                             loom->GetBoundsInScreen().Contains(point);
    if (!inside_loom) {
      StopDwell();
      suppress_loom_ = false;
    }
    if (type == ui::EventType::kMouseDragged ||
        (type == ui::EventType::kMousePressed && !inside_loom && !inside_tabs)) {
      Dismiss(/*restore_focus=*/false);
      return;
    }
    if (view_->left_loom_coordinator_->IsLoomPeeking() && !inside_loom) {
      Dismiss(/*restore_focus=*/false);
      return;
    }
    if (!inside_tabs && !tabs_lock_held_for_loom_) {
      tabs_lock_.reset();
    }
    if (inside_loom && !suppress_loom_ && !tick_.IsRunning() &&
        loom->width() == magican::LeftLoomCoordinator::kFoldedWidth) {
      tick_.Start(FROM_HERE, magican::RailHoverDwell::kSampleInterval, this,
                  &LeftLoomInput::Sample);
    }
  }

 private:
  void StopDwell() {
    tick_.Stop();
    dwell_.Reset();
  }

  void AnimationProgressed(const gfx::Animation* animation) override {
    auto* coordinator = view_->left_loom_coordinator_.get();
    bool commit_fold = false;
    if (animation == &dock_motion_) {
      commit_fold = coordinator->SetDockProgress(
          dock_start_width_, animation->GetCurrentValue());
    } else {
      coordinator->SetPeekProgress(animation->GetCurrentValue());
    }
    // Dock and peek ticks repaint only the rail; the page's reserved width is
    // committed once at the start of an open or the end of a fold.
    if (views::View* rail = view_->left_loom_rail_;
        rail && rail->GetVisible() && rail->parent()) {
      const int painted = coordinator->PaintedWidth(
          coordinator->PaintedDockWidth(), rail->parent()->width());
      if (rail->width() != painted) {
        gfx::Rect bounds = rail->bounds();
        bounds.set_width(painted);
        rail->SetBoundsRect(bounds);
      }
    }
    if (commit_fold) {
      view_->InvalidateLayout();
    }
  }

  void AnimationEnded(const gfx::Animation* animation) override {
    if (animation == &peek_motion_ && tabs_lock_held_for_loom_ &&
        !view_->left_loom_coordinator_->IsLoomPeeking()) {
      tabs_lock_.reset();
      tabs_lock_held_for_loom_ = false;
    }
  }

  void SetPeek(bool peeking, bool settle_immediately = false) {
    view_->left_loom_coordinator_->SetLoomPeeking(peeking);
    const base::TimeDelta duration =
        view_->LeftRailAnimationDuration(/*peek=*/true)
            .value_or(base::TimeDelta());
    if (settle_immediately || duration.is_zero()) {
      peek_motion_.Reset(peeking ? 1.0 : 0.0);
      view_->left_loom_coordinator_->SetPeekProgress(peeking ? 1.0 : 0.0);
    } else {
      peek_motion_.SetSlideDuration(duration);
      if (peeking) {
        peek_motion_.Show();
      } else {
        peek_motion_.Hide();
      }
    }
    view_->InvalidateLayout();
  }

  void Sample() {
    auto* loom = view_->left_loom_rail_.get();
    const auto* tabs = view_->vertical_tab_strip_region_view_.get();
    auto* widget = view_->GetWidget();
    auto* controller =
        tabs::VerticalTabStripStateController::From(view_->browser());
    const gfx::Point point = display::Screen::Get()->GetCursorScreenPoint();
    const gfx::Rect bounds = loom->GetBoundsInScreen();
    if (!widget || !widget->IsActive() || widget->HasCapture() ||
        views::MenuController::GetActiveInstance() ||
        TabDragController::IsActive() ||
        (controller && controller->IsResizing()) ||
        view_->left_loom_coordinator_->IsThreadOnLeft() ||
        !view_->GetProfile()->GetPrefs()->GetBoolean(
            prefs::kVerticalTabsExpandOnHoverEnabled) ||
        !view_->left_loom_coordinator_->loom_available() || suppress_loom_ ||
        !loom->GetVisible() ||
        loom->width() != magican::LeftLoomCoordinator::kFoldedWidth ||
        !bounds.Contains(point) ||
        (tabs && tabs->GetVisible() &&
         tabs->GetBoundsInScreen().Contains(point))) {
      StopDwell();
      return;
    }

    if (tabs && tabs->GetVisible()) {
      const auto motion =
          BrowserAnimationController::From(view_->browser())
              ->GetCurrentMotion(TabStripAnimations::kVerticalTabStrip);
      if (tabs->IsExpandedOnHover() ||
          motion == TabStripAnimations::kCollapseOnHover) {
        // Do not carry dwell accumulated over Tabs into a fresh Loom hover.
        dwell_.Reset();
        return;
      }
    }

    const int inside_edge = base::i18n::IsRTL() ? bounds.x() : bounds.right();
    const bool near_edge =
        std::abs(point.x() - inside_edge) <=
        GetLayoutConstant(LayoutConstant::kVerticalTabStripHorizontalPadding);
    if (!dwell_.Sample(point.x(), near_edge, base::TimeTicks::Now())) {
      return;
    }

    StopDwell();
    OpenLoomPeek();
  }

  const raw_ref<BrowserView> view_;
  base::RepeatingTimer tick_;
  magican::RailHoverDwell dwell_;
  std::unique_ptr<ExpandOnHoverLock> tabs_lock_;
  bool tabs_lock_held_for_loom_ = false;
  views::ViewTracker focus_before_peek_;
  bool suppress_loom_ = false;
  int dock_start_width_ = magican::LeftLoomCoordinator::kFoldedWidth;
  gfx::SlideAnimation dock_motion_{this};
  gfx::SlideAnimation peek_motion_{this};
  std::unique_ptr<views::EventMonitor> monitor_;
};

// Implements the exclusive access context and bubble context.
class BrowserView::ExclusiveAccessContextImpl
    : public ExclusiveAccessContext,
      public ExclusiveAccessBubbleViewsContext {
 public:
  explicit ExclusiveAccessContextImpl(BrowserView& browser_view)
      : browser_view_(browser_view) {}
  ExclusiveAccessContextImpl(const ExclusiveAccessContextImpl&) = delete;
  void operator=(const ExclusiveAccessContextImpl&) = delete;
  ~ExclusiveAccessContextImpl() override = default;

  ExclusiveAccessBubbleViews* exclusive_access_bubble() {
    return exclusive_access_bubble_.get();
  }

  bool IsFullscreen() const override { return browser_view_->IsFullscreen(); }

  Profile* GetProfile() override { return browser_view_->GetProfile(); }

  void UpdateUIForTabFullscreen() override {
    browser_view_->GetFrameView()->UpdateFullscreenTopUI();
    // Layout can change in vertical tabstrip mode when going from fullscreen
    // to tab fullscreen and vice-versa.
    browser_view_->InvalidateLayout();
  }

  WebContents* GetWebContentsForExclusiveAccess() override {
    return browser_view_->GetActiveWebContents();
  }

  bool CanUserEnterFullscreen() const override {
    return browser_view_->CanFullscreen();
  }

  bool CanUserExitFullscreen() const override {
#if BUILDFLAG(IS_CHROMEOS)
    if (features::IsUseUnifiedLockedStateControllerEnabled()) {
      return !chromeos::LockedStateController::From(browser_view_->browser())
                  ->IsLockedFullscreen();
    }
    return !platform_util::IsBrowserLockedFullscreen(browser_view_->browser());
#else
    return true;
#endif
  }

  ExclusiveAccessManager* GetExclusiveAccessManager() override {
    return ExclusiveAccessManager::From(browser_view_->browser());
  }

  ui::AcceleratorProvider* GetAcceleratorProvider() override {
    return &browser_view_.get();
  }

  gfx::NativeView GetBubbleParentView() const override {
    return browser_view_->GetWidget()->GetNativeView();
  }

  gfx::Rect GetClientAreaBoundsInScreen() const override {
    return browser_view_->GetWidget()->GetClientAreaBoundsInScreen();
  }

  bool IsImmersiveModeEnabled() const override {
    return ImmersiveModeController::From(browser_view_->browser())->IsEnabled();
  }

  gfx::Rect GetTopContainerBoundsInScreen() override {
    return browser_view_->top_container_->GetBoundsInScreen();
  }

  void DestroyAnyExclusiveAccessBubble() override {
    exclusive_access_bubble_.reset();
    exclusive_access_bubble_destruction_task_id_.reset();
  }

  void EnterFullscreen(const url::Origin& origin,
                       ExclusiveAccessBubbleType bubble_type,
                       FullscreenTabParams fullscreen_tab_params) override {
    int64_t display_id = fullscreen_tab_params.display_id;
    if (base::FeatureList::IsEnabled(features::kAsyncFullscreenWindowState)) {
      browser_view_->RequestFullscreen(true, display_id);
    } else {
      auto* screen = display::Screen::Get();
      auto display =
          screen->GetDisplayNearestWindow(browser_view_->GetNativeWindow());
      const bool requesting_another_screen =
          display_id != display.id() &&
          display_id != display::kInvalidDisplayId;
      if (IsFullscreen() && !requesting_another_screen) {
        // Nothing to do.
        return;
      }
      browser_view_->ProcessFullscreen(true, display_id);
    }
  }

  void ExitFullscreen() override {
    if (BrowserWindowFullscreenController::From(browser_view_->browser())
            ->IsForceFullscreen()) {
      return;
    }

    if (base::FeatureList::IsEnabled(features::kAsyncFullscreenWindowState)) {
      browser_view_->RequestFullscreen(false, display::kInvalidDisplayId);
    } else {
      if (!IsFullscreen()) {
        return;  // Nothing to do.
      }
      browser_view_->ProcessFullscreen(false, display::kInvalidDisplayId);
    }
  }

  void UpdateExclusiveAccessBubble(
      const ExclusiveAccessBubbleParams& params,
      ExclusiveAccessBubbleHideCallback first_hide_callback) override {
    // Whether we should remove the bubble if it exists, or not show the bubble.
    // TODO(jamescook): Figure out what to do with mouse-lock.
    bool should_close_bubble = false;
#if BUILDFLAG(IS_CHROMEOS)
    // Trusted pinned mode does not allow to escape. So do not show the bubble.
    should_close_bubble = !CanUserExitFullscreen();
#endif
    if (!params.has_download) {
      // ...TYPE_NONE indicates deleting the bubble, except when used with
      // download.
      should_close_bubble |= params.type == EXCLUSIVE_ACCESS_BUBBLE_TYPE_NONE;
#if BUILDFLAG(IS_CHROMEOS)
      // Immersive mode allows the toolbar to be shown, so do not show the
      // bubble. However, do show the bubble in a managed guest session (see
      // crbug.com/741069).
      // Immersive mode logic for downloads is handled by the download
      // controller.
      should_close_bubble |= ShouldUseImmersiveFullscreenForUrl(params.type) &&
                             !chromeos::IsManagedGuestSession();
#endif
    }

    if (should_close_bubble) {
      if (first_hide_callback) {
        std::move(first_hide_callback)
            .Run(ExclusiveAccessBubbleHideReason::kNotShown);
      }

      // If we intend to close the bubble but it has already been deleted no
      // action is needed.
      if (!exclusive_access_bubble_) {
        return;
      }
      // Exit if we've already queued up a task to close the bubble.
      if (exclusive_access_bubble_destruction_task_id_) {
        return;
      }
      // `HideImmediately()` will trigger a callback for the current bubble with
      // `ExclusiveAccessBubbleHideReason::kInterrupted` if available.
      exclusive_access_bubble_->HideImmediately();

      // Perform the destroy async. State updates in the exclusive access bubble
      // view may call back into this method. This otherwise results in
      // premature deletion of the bubble view and UAFs. See crbug.com/40063714.
      exclusive_access_bubble_destruction_task_id_ =
          exclusive_access_bubble_cancelable_task_tracker_.PostTask(
              base::SingleThreadTaskRunner::GetCurrentDefault().get(),
              FROM_HERE,
              base::BindOnce(
                  &ExclusiveAccessContextImpl::DestroyAnyExclusiveAccessBubble,
                  weak_ptr_factory_.GetWeakPtr()));
      return;
    }

    if (exclusive_access_bubble_) {
      if (exclusive_access_bubble_destruction_task_id_) {
        // We previously posted a destruction task, but now we want to reuse the
        // bubble. Cancel the destruction task.
        exclusive_access_bubble_cancelable_task_tracker_.TryCancel(
            exclusive_access_bubble_destruction_task_id_.value());
        exclusive_access_bubble_destruction_task_id_.reset();
      }
      exclusive_access_bubble_->Update(params, std::move(first_hide_callback));
      return;
    }

    exclusive_access_bubble_ = std::make_unique<ExclusiveAccessBubbleViews>(
        this, params, std::move(first_hide_callback));
  }

  bool IsExclusiveAccessBubbleDisplayed() const override {
    return exclusive_access_bubble_ && (exclusive_access_bubble_->IsShowing() ||
                                        exclusive_access_bubble_->IsVisible());
  }

  void OnExclusiveAccessUserInput() override {
    if (exclusive_access_bubble_.get()) {
      exclusive_access_bubble_->OnUserInput();
    }
  }

 private:
  const raw_ref<BrowserView> browser_view_;
  std::unique_ptr<ExclusiveAccessBubbleViews> exclusive_access_bubble_;
  // Tracks the task to asynchronously destroy the exclusive access bubble.
  base::CancelableTaskTracker exclusive_access_bubble_cancelable_task_tracker_;
  std::optional<base::CancelableTaskTracker::TaskId>
      exclusive_access_bubble_destruction_task_id_;
  base::WeakPtrFactory<ExclusiveAccessContextImpl> weak_ptr_factory_{this};
};

#if BUILDFLAG(IS_WIN)
class BrowserView::PipExclusionObserverImpl
    : public content::desktop_capture::PipScreenCaptureExclusionObserver {
 public:
  explicit PipExclusionObserverImpl(views::Widget* widget) : widget_(widget) {
    CHECK(widget_);
    content::desktop_capture::AddPipExclusionObserver(this);
  }

  PipExclusionObserverImpl(const PipExclusionObserverImpl&) = delete;
  PipExclusionObserverImpl& operator=(const PipExclusionObserverImpl&) = delete;

  ~PipExclusionObserverImpl() override {
    content::desktop_capture::RemovePipExclusionObserver(this);
  }

  // content::desktop_capture::PipScreenCaptureExclusionObserver:
  void OnExcludeFromScreenCaptureChanged(bool is_excluded) override {
    widget_->SetExcludeFromScreenCapture(is_excluded);
  }

 private:
  const raw_ptr<views::Widget> widget_;
};
#endif

///////////////////////////////////////////////////////////////////////////////
// BrowserView, public:

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
class BrowserView::ComposerSplitMotion : public gfx::AnimationDelegate {
 public:
  explicit ComposerSplitMotion(BrowserView& view) : view_(view) {}

  void Start(base::TimeDelta duration) {
    animation_.Stop();
    animation_.SetDuration(duration);
    animation_.Start();
  }
  void Stop() { animation_.Stop(); }

  bool is_animating() const { return animation_.is_animating(); }
  double progress() const { return animation_.GetCurrentValue(); }

 private:
  void AnimationProgressed(const gfx::Animation*) override {
    view_->PlaceComposerInFocusedPane();
  }

  void AnimationEnded(const gfx::Animation*) override {
    view_->PlaceComposerInFocusedPane();
  }

  const raw_ref<BrowserView> view_;
  gfx::LinearAnimation animation_{this};
};
#endif

BrowserView::BrowserView(BrowserWindowInterface* browser)
    : views::ClientView(nullptr, nullptr),
      exclusive_access_context_(
          std::make_unique<ExclusiveAccessContextImpl>(*this)),
      browser_(browser) {
  if (auto* manager = InitialWebUIWindowMetricsManager::From(browser_.get())) {
    manager->OnBrowserWindowCreated();
  }

  SetShowIcon(::ShouldShowWindowIcon(
      browser_.get(), AppUsesWindowControlsOverlay(), AppUsesTabbed()));

  // Layout deferral during startup is only intended for normal browser windows
  // (which experience redundant layout passes while loading the WebUI toolbar).
  // Non-normal windows (popups, app windows, etc.) do not use the WebUI toolbar
  // and must not defer layout while invisible.
  if (!GetIsNormalType()) {
    startup_layout_state_ = StartupLayoutState::kDisabled;
  }

  // In forced app mode, all size controls are always disabled. Otherwise, use
  // `create_params` to enable/disable specific size controls.
  if (IsRunningInForcedAppMode()) {
    SetHasWindowSizeControls(false);
  } else if (GetIsFloatingType()) {
    // Picture in picture and always-on-top popup windows must always have a
    // title, can never minimize, and can never maximize regardless of what the
    // params say.
    SetShowTitle(true);
    SetCanMinimize(false);
    SetCanMaximize(false);
    SetCanFullscreen(false);
    SetCanResize(true);
  } else {
    SetCanResize(
        BrowserInitState::From(&*browser_)->create_params().can_resize);
    SetCanMaximize(
        BrowserInitState::From(&*browser_)->create_params().can_maximize);
    SetCanFullscreen(
        BrowserInitState::From(&*browser_)->create_params().can_fullscreen);
    SetCanMinimize(true);
  }

  SetProperty(views::kElementIdentifierKey, kBrowserViewElementId);

  browser_->GetTabStripModel()->AddObserver(this);

  main_background_region_ =
      AddChildView(std::make_unique<MainBackgroundRegionView>(*this));
  main_background_region_->SetProperty(
      views::kElementIdentifierKey,
      BrowserViewLayoutViews::kMainBackgroundRegionElementId);

  top_container_ = AddChildView(std::make_unique<TopContainerView>(this));
  top_container_insertion_index_ = GetIndexOf(top_container_.get());

  toolbar_ = top_container_->AddChildView(
      std::make_unique<ToolbarView>(browser_.get(), this));

  top_container_separator_ = top_container_->AddChildView(
      ContentsSeparator::CreateContentsSeparator());
  top_container_separator_->SetProperty(views::kElementIdentifierKey,
                                        kContentsSeparatorTopEdgeElementId);

  auto multi_contents_view = std::make_unique<MultiContentsView>(
      this, std::make_unique<MultiContentsViewDelegateImpl>(*browser_));
  multi_contents_view_ = AddChildView(std::move(multi_contents_view));

  set_contents_view(multi_contents_view_);

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (GetIsNormalType() && GetProfile()->IsRegularProfile() &&
      !GetProfile()->IsOffTheRecord() &&
      base::FeatureList::IsEnabled(chrome::features::kMagicanNotifiers)) {
    const auto* init = BrowserInitState::From(&*browser_);
    const bool profile_publishers_allowed =
        init && !init->RequiresMagicanWorkspaceSession();
    notifiers_ = AddChildView(
        std::make_unique<magican::MagicanNotifiersView>(
            GetProfile(), profile_publishers_allowed));
#if BUILDFLAG(IS_MAC)
    notifiers_->SetRunsAttentionCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view, bool active,
           const magican::startup::WorkspaceWindowSession* workspace_session) {
          if (view && view->composer_bar_ && view->composer_ready_) {
            view->composer_bar_->SetRunsAttention(active, workspace_session);
          }
        },
        weak_ptr_factory_.GetWeakPtr()));
#endif
    notifiers_excerpt_subscription_ =
        magican::menus::ObserveContextualAssistExcerptSaves(
            base::BindRepeating(
                [](base::WeakPtr<BrowserView> view, content::WebContents* source,
                   int32_t tab_id, const std::string& excerpt_id,
                   const std::optional<gfx::Rect>& selection_screen_bounds,
                   bool require_scoped_drop) {
                  if (view && view->notifiers_ && source &&
                      view->GetActiveWebContents() == source) {
                    view->notifiers_->NotifyExcerptSaved(
                        excerpt_id, tab_id, selection_screen_bounds,
                        require_scoped_drop);
                  }
                },
                weak_ptr_factory_.GetWeakPtr()));
    notifiers_->SetEarControls(
        base::BindRepeating(
            [](base::WeakPtr<BrowserView> view,
               magican::mojom::NotifiersEarLoudness loudness) {
              auto* contents = view ? view->GetActiveWebContents() : nullptr;
              auto* helper = view ? view->ActiveNotifiersEar() : nullptr;
              if (!contents || contents->GetController().GetPendingEntry() ||
                  !helper || !helper->IsListening()) {
                return;
              }
              auto* service = helper->capture_service();
              if (!service) {
                return;
              }
              using Dial = magican::mojom::NotifiersEarLoudness;
              using Loudness = magican::em::Loudness;
              switch (loudness) {
                case Dial::kQuiet:
                  service->SetSelectionLoudness(Loudness::kQuiet);
                  break;
                case Dial::kGraded:
                  service->SetSelectionLoudness(Loudness::kGraded);
                  break;
                case Dial::kBold:
                  service->SetSelectionLoudness(Loudness::kBold);
                  break;
              }
            },
            weak_ptr_factory_.GetWeakPtr()),
        base::BindRepeating(
            [](base::WeakPtr<BrowserView> view) {
              auto* contents = view ? view->GetActiveWebContents() : nullptr;
              if (contents && !contents->GetController().GetPendingEntry()) {
                if (auto* helper = view->ActiveNotifiersEar()) {
                  helper->PauseListening();
                }
              }
            },
            weak_ptr_factory_.GetWeakPtr()));
    notifiers_->SetListenToTabCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view) {
          if (view) {
            view->StartListeningToActiveTab();
          }
        },
        weak_ptr_factory_.GetWeakPtr()));
    notifiers_->SetOpenReaderCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view) {
          if (!view || !view->GetWidget() || !view->GetWidget()->IsActive()) {
            return false;
          }
          auto* contents = view->GetActiveWebContents();
          return contents &&
                 contents->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() &&
                 !contents->GetController().GetPendingEntry() &&
                 read_anything::ReadAnythingEntryPointController::ShowInTab(
                     view->browser());
        },
        weak_ptr_factory_.GetWeakPtr()));
    notifiers_->SetPageContextSourceCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view) -> content::WebContents* {
          if (!view || !view->GetWidget() || !view->GetWidget()->IsActive() ||
              view->browser()->IsDeleteScheduled()) {
            return nullptr;
          }
          return view->GetActiveWebContents();
        },
        weak_ptr_factory_.GetWeakPtr()));
    notifiers_->SetOpenAppPathCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view, const GURL& destination) {
          if (!view || !view->GetWidget() || !view->GetWidget()->IsActive() ||
              view->browser()->IsDeleteScheduled()) {
            return false;
          }
          if (destination.path() == "/loom" && !view->IsMagicanPanelOnLeft()) {
            const auto result = view->FocusLeftLoom();
            if (result == LeftLoomFocusResult::kShown) {
              return view->left_loom_rail_ &&
                     magican::ShowLeftLoomRuns(*view->left_loom_rail_);
            }
            if (!ShouldUseLoomFallback(result)) {
              return false;
            }
          }
          return chrome::AddSelectedTabWithURL(view->browser(), destination,
                                               ui::PAGE_TRANSITION_LINK) !=
                 nullptr;
        },
        weak_ptr_factory_.GetWeakPtr()));
    notifiers_->SetOpenPageInfoCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view) {
          if (!view || !view->GetWidget() || !view->GetWidget()->IsActive()) {
            return false;
          }
          auto* contents = view->GetActiveWebContents();
          auto* location = view->GetLocationBarView();
          if (!contents || !location ||
              !contents->GetLastCommittedURL().SchemeIsHTTPOrHTTPS() ||
              contents->GetController().GetPendingEntry()) {
            return false;
          }
          auto* composer = view->composer_bar_.get();
          return composer && composer->IsDrawn()
                     ? location->ShowPageInfoDialogFrom(composer)
                     : location->ShowPageInfoDialog();
        },
        weak_ptr_factory_.GetWeakPtr()));
  }
#endif

  // InfoBarContainer needs to be added as a child here for drop-shadow, but
  // needs to come after toolbar in focus order (see EnsureFocusOrder()).
  infobar_container_ =
      AddChildView(std::make_unique<InfoBarContainerView>(this));

  // This frames some/all of the top container plus infobars, contents, and
  // contents-height side panel when the toolbar-height side panel is visible.
  // It must render after those elements.
  const bool page_card_uses_hairline =
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
      GetIsNormalType() && GetProfile()->IsRegularProfile() &&
      !GetProfile()->IsOffTheRecord() &&
      (base::FeatureList::IsEnabled(chrome::features::kMagicanComposerBar) ||
       base::FeatureList::IsEnabled(chrome::features::kMagicanLeftLoom));
#else
      false;
#endif
  main_shadow_overlay_ = AddChildView(
      std::make_unique<ShadowOverlayView>(*this, page_card_uses_hairline));
  main_shadow_overlay_->SetProperty(
      views::kElementIdentifierKey,
      BrowserViewLayoutViews::kShadowOverlayElementId);

  side_panel_ = AddChildView(std::make_unique<SidePanel>(this));

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (GetIsNormalType() && GetProfile()->IsRegularProfile() &&
      !GetProfile()->IsOffTheRecord()) {
    selection_controls_ =
        std::make_unique<magican::em::MagicanSelectionControls>(*this);
  }
  if (GetIsNormalType() && GetProfile()->IsRegularProfile() &&
      !GetProfile()->IsOffTheRecord() &&
      base::FeatureList::IsEnabled(chrome::features::kMagicanComposerBar)) {
    composer_floor_slot_ = AddChildView(std::make_unique<views::View>());
    composer_floor_slot_->SetVisible(false);
    composer_floor_slot_->SetCanProcessEventsWithinSubtree(false);
    composer_bar_ = AddChildView(std::make_unique<magican::ComposerBarView>(
        *browser_,
        base::BindRepeating(&BrowserView::OnComposerDocumentReady,
                            weak_ptr_factory_.GetWeakPtr()),
        base::BindRepeating(
            [](base::WeakPtr<BrowserView> view) -> uint32_t {
              auto* page = view ? view->GetActiveContentsWebView() : nullptr;
              return page ? std::max(0, page->height()) : 0;
            },
            weak_ptr_factory_.GetWeakPtr()),
        base::BindRepeating(&BrowserView::ShowComposerPageInfo,
                            weak_ptr_factory_.GetWeakPtr()),
        base::BindRepeating(&BrowserView::UpdateComposerTopRow,
                            weak_ptr_factory_.GetWeakPtr())));
#if BUILDFLAG(IS_MAC)
    composer_bar_->SetDisplayedRunPublisher(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view, const std::string& id) {
          if (view && view->notifiers_) {
            view->notifiers_->SetDisplayedRunId(id);
          }
        },
        weak_ptr_factory_.GetWeakPtr()));
#endif
    composer_split_switch_ = AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&BrowserView::SwitchComposerSplitSide,
                            weak_ptr_factory_.GetWeakPtr()),
        u"Switch split side"));
    composer_split_switch_->SetBackground(
        views::CreateRoundedRectBackground(ui::kColorSysSurfaceVariant, 16));
    composer_split_switch_->SetVisible(false);
  }
  if (browser_->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL &&
      GetProfile()->IsRegularProfile() && !GetProfile()->IsOffTheRecord() &&
      base::FeatureList::IsEnabled(chrome::features::kMagicanLeftLoom)) {
    left_loom_coordinator_ = std::make_unique<magican::LeftLoomCoordinator>();
    left_loom_coordinator_->SetPreferredWidth(
        GetProfile()->GetPrefs()->GetInteger(prefs::kMagicanLeftLoomWidth));
    left_loom_rail_ = AddChildView(magican::CreateLeftLoomWebView(
        *browser_, *this,
        base::BindRepeating(&BrowserView::OnLeftLoomDocumentEvent,
                            weak_ptr_factory_.GetWeakPtr())));
    left_loom_rail_->SetVisible(false);
    left_loom_rail_->SetOnEscCallback(base::BindRepeating(
        [](base::WeakPtr<BrowserView> view) {
          return view && view->DismissLeftRailPeekForEscape();
        },
        weak_ptr_factory_.GetWeakPtr()));
    left_loom_resize_ = AddChildView(std::make_unique<views::ResizeArea>(
        static_cast<views::ResizeAreaDelegate*>(this)));
    left_loom_resize_->SetVisible(false);
    left_loom_resize_->GetViewAccessibility().SetName(u"Resize Loom");
    left_loom_resize_->GetViewAccessibility().SetRole(ax::mojom::Role::kSlider);
    auto move_panel = std::make_unique<views::LabelButton>(
        base::BindRepeating(&BrowserView::MoveMagicanPanelRight,
                            weak_ptr_factory_.GetWeakPtr()),
        u"→");
    move_panel->SetEnabledTextColors(kColorToolbarText);
    move_panel->SetTooltipText(u"Move Thread to the right");
    move_panel->GetViewAccessibility().SetName(u"Move Thread to the right");
    move_panel->SetVisible(false);
    left_loom_move_panel_ = AddChildView(std::move(move_panel));
  }
#endif

  // Tabstrip comes basically last because it should be before toolbar in the
  // focus order but also needs to paint on top of everything.
  horizontal_tab_strip_region_view_ =
      AddChildView(CreateHorizontalTabStripRegionView(this));
  horizontal_tab_strip_region_insertion_index_ =
      GetIndexOf(horizontal_tab_strip_region_view_.get());

  auto* const vertical_tab_strip_state_controller =
      tabs::VerticalTabStripStateController::From(browser_);
  if (vertical_tab_strip_state_controller) {
    auto vertical_tab_strip_container =
        std::make_unique<VerticalTabStripRegionView>(
            vertical_tab_strip_state_controller,
            BrowserActions::From(browser_)->root_action_item(), this);

    if (features::IsGlassFrameEnabled()) {
      vertical_tab_strip_background_blur_backdrop_ = AddChildView(
          std::make_unique<VerticalTabStripBackgroundBlurBackdrop>());
    }
    vertical_tab_strip_region_view_ =
        AddChildView(std::move(vertical_tab_strip_container));
    if (left_loom_coordinator_) {
      vertical_tab_strip_region_view_->SetMagicanTabOverviewAction(
          base::BindRepeating(&BrowserView::OpenMagicanTabOverview,
                              weak_ptr_factory_.GetWeakPtr()));
    }

    vertical_tab_strip_top_corner_ =
        AddChildView(std::make_unique<CustomFloatingCorner>(
            *this, CornerOrientation::kTopLeading,
            views::ShapeContextTokens::kContentSeparatorRadius,
            CustomFloatingCorner::FrameTheme(), kColorVerticalTabStripShadow,
            /*is_vertical_window_edge=*/true));
    vertical_tab_strip_top_corner_->SetProperty(
        views::kElementIdentifierKey,
        BrowserViewLayoutViews::kVerticalTabStripTopCornerElementId);
    vertical_tab_strip_bottom_corner_ =
        AddChildView(std::make_unique<CustomFloatingCorner>(
            *this, CornerOrientation::kBottomLeading,
            views::ShapeContextTokens::kContentSeparatorRadius,
            CustomFloatingCorner::FrameTheme(), kColorVerticalTabStripShadow,
            /*is_vertical_window_edge=*/true));
    vertical_tab_strip_bottom_corner_->SetProperty(
        views::kElementIdentifierKey,
        BrowserViewLayoutViews::kVerticalTabStripBottomCornerElementId);
  } else {
    horizontal_tab_strip_region_view_->InitializeTabStrip();
  }

  if (auto* const organizer_panel_controller =
          OrganizerPanelController::From(browser_)) {
    organizer_tray_ =
        AddChildView(std::make_unique<OrganizerTrayView>(*browser_, this));
    organizer_panel_controller->SetPanelView(
        base::PassKey<BrowserView>(), OrganizerPanelView::Create(*browser_));
  }

  // Create do-nothing view for the sake of controlling the z-order of the find
  // bar widget.
  find_bar_host_view_ = AddChildView(std::make_unique<View>());

  window_scrim_view_ = AddChildView(std::make_unique<ScrimView>());
  window_scrim_view_->layer()->SetName("BrowserView:WindowScrimView");

  side_panel_content_transition_scrim_view_ =
      AddChildView(std::make_unique<ScrimView>(kColorToolbar));
  side_panel_content_transition_scrim_view_->layer()->SetOpacity(0.0f);
  side_panel_content_transition_scrim_view_->SetVisible(false);

#if BUILDFLAG(IS_WIN)
  // Create a custom JumpList and add it to an observer of TabRestoreService
  // so we can update the custom JumpList when a tab is added or removed.
  // JumpList is created asynchronously with a low priority to not delay the
  // startup.
  if (JumpList::Enabled()) {
    content::BrowserThread::PostBestEffortTask(
        FROM_HERE, base::SingleThreadTaskRunner::GetCurrentDefault(),
        base::BindOnce(&BrowserView::CreateJumpList,
                       weak_ptr_factory_.GetWeakPtr()));
  }
#endif

  registrar_.Init(GetProfile()->GetPrefs());
#if BUILDFLAG(IS_MAC)
  if (GetProfile()->GetPrefs()->FindPreference(
          magican::theme::kAppearancePref)) {
    registrar_.Add(magican::theme::kAppearancePref,
                   base::BindRepeating(&BrowserView::OnTerminalLookChanged,
                                       weak_ptr_factory_.GetWeakPtr()));
    OnTerminalLookChanged();
  }
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (composer_bar_) {
    registrar_.Add(prefs::kMagicanComposerAtTop,
                   base::BindRepeating(&BrowserView::UpdateComposerDock,
                                        weak_ptr_factory_.GetWeakPtr()));
  }
#endif
  registrar_.Add(
      prefs::kFullscreenAllowed,
      base::BindRepeating(&BrowserView::UpdateFullscreenAllowedFromPolicy,
                          base::Unretained(this), CanFullscreen()));
  UpdateFullscreenAllowedFromPolicy(CanFullscreen());

  WebUIContentsPreloadManager::GetInstance()->WarmupForBrowser(browser_.get());

  browser_->GetFeatures().InitPostBrowserViewConstruction(this);

  if (auto* theme_observer = BrowserWindowThemeObserver::From(browser_.get())) {
    theme_changed_subscription_ =
        theme_observer->RegisterThemeChangedCallback(base::BindRepeating(
            &BrowserView::UserChangedTheme, base::Unretained(this)));
  }

  if (auto* zoom_observer = BrowserWindowZoomObserver::From(browser_.get())) {
    zoom_changed_subscription_ =
        zoom_observer->RegisterZoomChangedCallback(base::BindRepeating(
            &BrowserView::ZoomChangedForActiveTab, base::Unretained(this)));
  }

  if (vertical_tab_strip_state_controller) {
    if (left_loom_coordinator_) {
      left_loom_coordinator_->SetTabsEnabled(
          vertical_tab_strip_state_controller->ShouldDisplayVerticalTabs(),
          vertical_tab_strip_state_controller->GetPreferredCollapsed());
      vertical_tab_strip_state_controller->SetCollapseRequestCallback(
          base::BindRepeating(&BrowserView::OnLeftLoomTabCollapseRequested,
                              weak_ptr_factory_.GetWeakPtr()));
    }
    vertical_tab_subscription_ =
        vertical_tab_strip_state_controller->RegisterOnModeChanged(
            base::BindRepeating(&BrowserView::OnVerticalTabStripModeChanged,
                                base::Unretained(this)));
  }

  GetViewAccessibility().SetRole(ax::mojom::Role::kClient);

  if (GetFocusManager()) {
    focus_manager_observation_.Observe(GetFocusManager());
  }

  if (auto* global_error_service =
          GlobalErrorServiceFactory::GetForProfile(GetProfile())) {
    global_error_observation_.Observe(global_error_service);
  }

#if BUILDFLAG(IS_CHROMEOS)
  // With the unified controller, LockedStateController handles the window
  // updates done in OnLockedForOnTaskUpdated().
  if (!features::IsUseUnifiedLockedStateControllerEnabled()) {
    on_locked_task_subscription_ =
        ash::boca::OnTaskLockedController::From(browser_)
            ->AddLockedForOnTaskUpdatedCallback(
                base::BindRepeating(&BrowserView::OnLockedForOnTaskUpdated,
                                    base::Unretained(this)));
  }
#endif

  // This must be set before BrowserView::AddedToWidget() which relies on
  // a fully-initialized BrowserAnimationController for initial layout setup.
  auto* const animation_controller = BrowserAnimationController::From(browser_);
  CHECK(animation_controller);
  animation_controller->set_browser_view(this);
}

BrowserView::~BrowserView() {
#if BUILDFLAG(IS_MAC)
  RevokeMagicanTapeSheet();
  CloseMagicanTapeSheetView();
  if (magican_startup_listener_) {
    magican::startup::GetStartupSession().RemoveListener(
        magican_startup_listener_);
  }
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  notifiers_capture_subscriptions_.clear();
  notifiers_excerpt_subscription_ = {};
  notifiers_ = nullptr;
  composer_split_motion_.reset();
  composer_floor_slot_ = nullptr;
  composer_split_switch_ = nullptr;
  composer_bar_ = nullptr;
#endif
  left_loom_input_.reset();
  // Remove the layout manager to avoid dangling. This needs to be earlier than
  // other cleanups that destroy views referenced in the layout manager.
  SetLayoutManager(nullptr);

  tab_search_bubble_host_.reset();

  global_error_observation_.Reset();

  // Destroy the top controls slide controller first as it depends on the
  // tabstrip model and the browser frame.
  top_controls_slide_controller_.reset();

  // All the tabs should have been destroyed already. If we were closed by the
  // OS with some tabs than the BrowserNativeWidget should have destroyed them.
  CHECK_EQ(0, browser_->GetTabStripModel()->count(), base::NotFatalUntil::M162);

  // Stop the animation timer explicitly here to avoid running it in a nested
  // message loop, which may run by Browser destructor.
  loading_animation_timer_.Stop();

  // Reset autofill bubble handler to make sure it does not out-live toolbar,
  // since it is responsible for showing autofill related bubbles from toolbar's
  // child views and it is an observer for avatar toolbar button if any.
  autofill_bubble_handler_.reset();

  // These are raw pointers to child views, so they need to be set to null
  // before `RemoveAllChildViews()` is called to avoid dangling.
  browser_widget_ = nullptr;
  main_background_region_ = nullptr;
  top_container_ = nullptr;
  web_app_frame_toolbar_ = nullptr;
  web_app_window_title_ = nullptr;
  horizontal_tab_strip_region_view_ = nullptr;

  toolbar_ = nullptr;
  top_container_separator_ = nullptr;
  find_bar_host_view_ = nullptr;
  infobar_container_ = nullptr;
  multi_contents_view_ = nullptr;
  main_shadow_overlay_ = nullptr;
  window_scrim_view_ = nullptr;
  side_panel_content_transition_scrim_view_ = nullptr;
  vertical_tab_strip_region_view_ = nullptr;
  left_loom_rail_ = nullptr;
  left_loom_resize_ = nullptr;
  left_loom_move_panel_ = nullptr;
  vertical_tab_strip_background_blur_backdrop_ = nullptr;
  vertical_tab_strip_top_corner_ = nullptr;
  vertical_tab_strip_bottom_corner_ = nullptr;
  organizer_tray_ = nullptr;
  side_panel_ = nullptr;

#if BUILDFLAG(IS_MAC)
  tab_overlay_view_ = nullptr;

  overlay_widget_.reset();
  tab_overlay_widget_.reset();
#endif

  // Child views maintain PrefMember attributes that point to
  // OffTheRecordProfile's PrefService which gets deleted by ~Browser.
  RemoveAllChildViews();
}

// static
BrowserWindow* BrowserWindow::FindBrowserWindowWithWebContents(
    content::WebContents* web_contents) {
  // Check first to see if the we can find a top level widget for the
  // `web_contents`. This covers the case of searching for the browser window
  // associated with a non-tab contents and the active tab contents. Fall back
  // to searching the tab strip model for a tab contents match. This later
  // search is necessary as a tab contents can be swapped out of the browser
  // window's ContentWebView on a tab switch and may disassociate with its top
  // level NativeView.
  if (const auto* widget = views::Widget::GetTopLevelWidgetForNativeView(
          web_contents->GetNativeView())) {
    return BrowserView::GetBrowserViewForNativeWindow(
        widget->GetNativeWindow());
  }
  const auto* browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(web_contents);
  return browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
}

// static
BrowserView* BrowserView::GetBrowserViewForNativeWindow(
    gfx::NativeWindow window) {
  views::Widget* widget = views::Widget::GetWidgetForNativeWindow(window);
  return widget ? reinterpret_cast<BrowserView*>(
                      widget->GetNativeWindowProperty(kBrowserViewKey))
                : nullptr;
}

// static
#if BUILDFLAG(IS_MAC)
namespace {

// Abort if the browser UI submits new paint while the renderer is sampling.
// Renderer child surfaces submit to Viz independently of this Views tree.
class VisiblePageCommitFence final : public ui::CompositorObserver {
 public:
  VisiblePageCommitFence(ui::Compositor& compositor,
                         base::RepeatingCallback<bool()> coverage)
      : coverage_(std::move(coverage)) {
    observation_.Observe(&compositor);
  }

  bool IsCurrent() const {
    return committed_clear_frame_ && !invalidated_ && coverage_.Run();
  }

 private:
  void OnCompositingDidCommit(ui::Compositor* compositor) override {
    if (committed_clear_frame_ || !coverage_.Run()) {
      invalidated_ = true;
      return;
    }
    committed_clear_frame_ = true;
  }

  void OnCompositingShuttingDown(ui::Compositor* compositor) override {
    invalidated_ = true;
    observation_.Reset();
  }

  base::RepeatingCallback<bool()> coverage_;
  bool committed_clear_frame_ = false;
  bool invalidated_ = false;
  base::ScopedObservation<ui::Compositor, ui::CompositorObserver> observation_{
      this};
};

bool ViewCoversPage(views::View& view,
                    const gfx::Rect& screen_bounds,
                    const std::vector<const views::View*>& empty_overlays) {
  if (!view.IsDrawn() || std::ranges::contains(empty_overlays, &view)) {
    return false;
  }
  if (view.GetBoundsInScreen().Intersects(screen_bounds)) {
    return true;
  }
  return std::ranges::any_of(view.children(), [&](views::View* child) {
    return ViewCoversPage(*child, screen_bounds, empty_overlays);
  });
}

bool LayerCoversPage(ui::Layer& layer,
                     const ui::Layer& root,
                     const gfx::RectF& layer_bounds,
                     const std::vector<const views::View*>& empty_overlays) {
  if (!layer.visible() && !layer.GetTargetVisibility()) {
    return false;
  }
  if (layer.GetAnimator()->is_animating()) {
    return true;
  }
  if (layer.opacity() == 0.f ||
      std::ranges::any_of(empty_overlays, [&](const views::View* overlay) {
        return overlay->layer() == &layer && layer.children().empty();
      })) {
    return false;
  }
  gfx::Transform to_root;
  if (!layer.GetTransformRelativeTo(&root, &to_root)) {
    return true;
  }
  if (layer.type() != ui::LAYER_NOT_DRAWN &&
      to_root.MapRect(gfx::RectF(gfx::SizeF(layer.bounds().size())))
          .Intersects(layer_bounds)) {
    return true;
  }
  return std::ranges::any_of(layer.children(), [&](ui::Layer* child) {
    return LayerCoversPage(*child, root, layer_bounds, empty_overlays);
  });
}

}  // namespace

void BrowserView::RequestVisiblePageCoverageCheck(
    content::WebContents& contents,
    base::OnceCallback<void(base::RepeatingCallback<bool()>)> reply) {
  if (!HasClearVisiblePageArea(contents)) {
    std::move(reply).Run({});
    return;
  }
  auto coverage = base::BindRepeating(
      [](base::WeakPtr<BrowserView> host,
         base::WeakPtr<content::WebContents> contents,
         const gfx::Rect& original_bounds) {
        return host && contents &&
               contents->GetContainerBounds() == original_bounds &&
               host->HasClearVisiblePageArea(*contents);
      },
      GetAsWeakPtr(), contents.GetWeakPtr(), contents.GetContainerBounds());

  auto* compositor = GetWidget()->GetCompositor();
  compositor->RequestSuccessfulPresentationTimeForNextFrame(base::BindOnce(
      [](std::unique_ptr<VisiblePageCommitFence> fence,
         base::OnceCallback<void(base::RepeatingCallback<bool()>)> reply,
         const viz::FrameTimingDetails&) {
        if (!fence->IsCurrent()) {
          std::move(reply).Run({});
          return;
        }
        std::move(reply).Run(base::BindRepeating(
            &VisiblePageCommitFence::IsCurrent, base::Owned(fence.release())));
      },
      std::make_unique<VisiblePageCommitFence>(*compositor,
                                               std::move(coverage)),
      std::move(reply)));
  compositor->ScheduleFullRedraw();
}

bool BrowserView::HasClearVisiblePageArea(content::WebContents& contents) {
  auto* widget = GetWidget();
  auto* container = multi_contents_view_
                        ? multi_contents_view_->GetActiveContentsContainerView()
                        : nullptr;
  auto* page = container ? container->contents_view() : nullptr;
  if (!widget || !widget->IsVisible() || !widget->IsActive() ||
      !widget->GetCompositor() || !page || page->web_contents() != &contents ||
      !page->IsDrawn() || page->GetVisibleBounds() != page->GetLocalBounds() ||
      !page->holder() || !page->holder()->IsDrawn() ||
      page->holder()->native_view() != contents.GetNativeView() ||
      page->holder()->GetBoundsInScreen() != page->GetBoundsInScreen() ||
      contents.GetContainerBounds() != page->GetBoundsInScreen() ||
      contents.GetVisibility() != content::Visibility::VISIBLE) {
    return false;
  }
  gfx::Rect screen_bounds = page->GetBoundsInScreen();
  if (screen_bounds.width() < 320 || screen_bounds.height() < 320) {
    return false;
  }

  // The renderer samples only the central half. The larger central region
  // checked here leaves room for scrollbars and integer coordinate rounding.
  screen_bounds.Inset(
      gfx::Insets::VH(screen_bounds.height() / 8, screen_bounds.width() / 8));
  const auto empty_overlays = container->EmptyPageOverlaysForExcerpt();
  if (std::ranges::any_of(page->children(), [&](views::View* child) {
        return child != page->holder() &&
               ViewCoversPage(*child, screen_bounds, empty_overlays);
      })) {
    return false;
  }

  // Walk the displayed Views tree as well as the compositor stack. A sibling
  // can paint real pixels while refusing all pointer events.
  for (views::View* branch = page; branch->parent();
       branch = branch->parent()) {
    if (!branch->GetTransform().IsIdentityOrTranslation() ||
        !branch->clip_path().isEmpty()) {
      return false;
    }
    const auto siblings = branch->parent()->GetChildrenInZOrder();
    auto here = std::ranges::find(siblings, branch);
    if (here == siblings.end() ||
        std::ranges::any_of(
            std::next(here), siblings.end(), [&](views::View* view) {
              return ViewCoversPage(*view, screen_bounds, empty_overlays);
            })) {
      return false;
    }
  }

  auto* root_layer = widget->GetLayer();
  auto* page_layer = page->layer();
  if (!root_layer || !page_layer || !root_layer->Contains(page_layer) ||
      page_layer->bounds().size() != page->size()) {
    return false;
  }
  gfx::Rect local_bounds(page->size());
  local_bounds.Inset(
      gfx::Insets::VH(local_bounds.height() / 8, local_bounds.width() / 8));
  gfx::Transform page_to_root;
  if (!page_layer->GetTransformRelativeTo(root_layer, &page_to_root) ||
      !page_to_root.IsIdentityOrTranslation()) {
    return false;
  }
  const gfx::RectF layer_bounds =
      page_to_root.MapRect(gfx::RectF(local_bounds));
  const auto* content_layer = page->holder()->GetUILayer();
  if (std::ranges::any_of(page_layer->children(), [&](ui::Layer* child) {
        return child != content_layer &&
               LayerCoversPage(*child, *root_layer, layer_bounds,
                               empty_overlays);
      })) {
    return false;
  }
  for (auto* layer = page_layer; layer != root_layer; layer = layer->parent()) {
    auto* parent = layer->parent();
    if (!layer->visible() || layer->opacity() != 1.f ||
        layer->layer_mask_layer() || layer->HasGradientMask() ||
        layer->GetAnimator()->is_animating()) {
      return false;
    }
    gfx::Transform to_root;
    if (!layer->GetTransformRelativeTo(root_layer, &to_root) ||
        !to_root.IsIdentityOrTranslation()) {
      return false;
    }
    // Keep the accepted region away from all rounded clipping, including a
    // rounded parent rather than just the page WebView's own layer.
    const auto& radii = layer->rounded_corner_radii();
    gfx::RectF inside(gfx::SizeF(layer->bounds().size()));
    if (!radii.IsEmpty()) {
      inside.Inset(std::max({radii.upper_left(), radii.upper_right(),
                             radii.lower_left(), radii.lower_right()}));
    }
    if ((layer == page_layer || layer->GetMasksToBounds() ||
         !radii.IsEmpty()) &&
        !to_root.MapRect(inside).Contains(layer_bounds)) {
      return false;
    }
    const auto& siblings = parent->children();
    auto here = std::ranges::find_if(
        siblings, [layer](ui::Layer* sibling) { return sibling == layer; });
    if (here == siblings.end() ||
        std::ranges::any_of(
            std::next(here), siblings.end(), [&](ui::Layer* above) {
              return LayerCoversPage(*above, *root_layer, layer_bounds,
                                     empty_overlays);
            })) {
      return false;
    }
  }

  auto native_view = widget->GetNativeView();
  if (!native_view) {
    return false;
  }
  auto widgets = views::Widget::GetAllChildWidgets(native_view);
  widgets.merge(views::Widget::GetAllOwnedWidgets(native_view));
  if (std::ranges::any_of(widgets, [&](const views::Widget* child) {
        return child != widget && child->IsVisible() &&
               child->GetWindowBoundsInScreen().Intersects(screen_bounds);
      })) {
    return false;
  }
  return HasClearNativePageArea(screen_bounds);
}
#endif

BrowserView* BrowserView::GetBrowserViewForBrowser(
    const BrowserWindowInterface* browser) {
  // In unit tests, the BrowserWindow may not be a BrowserView even
  // in Views Browser builds. Always go through the ForNativeWindow path, which
  // is robust against being given any kind of native window.
  //
  // Also, tests don't always have a non-null NativeWindow backing the
  // BrowserWindow, so be sure to check for that as well.
  //
  // Lastly note that this function can be called during construction of
  // Browser, at which point `browser->GetWindow()` might return nullptr.
  if (!browser->GetWindow() || !browser->GetWindow()->GetNativeWindow()) {
    return nullptr;
  }
  return GetBrowserViewForNativeWindow(browser->GetWindow()->GetNativeWindow());
}

// static
void BrowserView::SetDisableRevealerDelayForTesting(bool disable) {
  g_disable_revealer_delay_for_testing = disable;
}

gfx::Rect BrowserView::GetFindBarBoundingBox() const {
  gfx::Rect contents_bounds = multi_contents_view_->ConvertRectToWidget(
      multi_contents_view_->GetLocalBounds());

  // If the location bar is visible use it to position the bounding box,
  // otherwise use the contents container.
  auto* const immersive_mode_controller =
      ImmersiveModeController::From(browser());
  if (!immersive_mode_controller->IsEnabled() ||
      immersive_mode_controller->IsRevealed()) {
    const gfx::Rect bounding_box =
        ToolbarButtonProvider::From(browser_)->GetFindBarBoundingBox(
            contents_bounds.bottom());
    if (!bounding_box.IsEmpty()) {
      return bounding_box;
    }
  }

  contents_bounds.Inset(gfx::Insets::TLBR(0, 0, 0, gfx::scrollbar_size()));
  return multi_contents_view_->GetMirroredRect(contents_bounds);
}

ClientFrameElementInfo BrowserView::GetFrameElementInfo() const {
  // We want to return tabstrip_->height(), but we might be called in the midst
  // of layout, when that hasn't yet been updated to reflect the current state.
  // So return what the tabstrip height _ought_ to be right now.
  ClientFrameElementInfo info;
  info.tabstrip_preferred_height =
      ShouldDrawTabStrip() && !ShouldDrawVerticalTabStrip() &&
              horizontal_tab_strip_region_view_ &&
              horizontal_tab_strip_region_view_->GetTabStripView()
          ? horizontal_tab_strip_region_view_->GetTabStripView()
                ->GetPreferredSize()
                .height()
          : 0;
  if (info.tabstrip_preferred_height) {
    info.magican_upper_deck_height =
        horizontal_tab_strip_region_view_->magican_deck_target();
  }
  if (toolbar_ && ShouldDrawVerticalTabStrip()) {
    info.toolbar_minimum_height = toolbar_->GetMinimumSize().height();
  } else if (web_app_frame_toolbar_ && ShouldDrawWebAppFrameToolbar()) {
    info.toolbar_minimum_height =
        web_app_frame_toolbar_->GetMinimumSize().height();
  }
  if (toolbar_ && IsToolbarVisible()) {
    info.toolbar_preferred_height = toolbar_->GetPreferredSize().height();
  }
  return info;
}

gfx::Size BrowserView::GetWebAppFrameToolbarPreferredSize() const {
  return web_app_frame_toolbar_ ? web_app_frame_toolbar_->GetPreferredSize()
                                : gfx::Size();
}

SidePanelAnimationContentView* BrowserView::SetSidePanelAnimationContent(
    std::unique_ptr<SidePanelAnimationContentView> content) {
  CHECK(!content || !GetSidePanelAnimationContent());
  SidePanelAnimationContentView* content_ptr = content.get();
  SidePanelAnimationContentView* current = GetSidePanelAnimationContent();
  GetBrowserViewLayout()->set_side_panel_animation_content(content_ptr);
  if (content) {
    // Insert the animation content at the scrim's index so that the scrim
    // covers the animation content when it is visible.
    const std::optional<size_t> scrim_index =
        GetIndexOf(side_panel_content_transition_scrim_view_.get());
    CHECK(scrim_index.has_value());
    AddChildViewAt(std::move(content), *scrim_index);
  } else if (current) {
    RemoveChildViewT(current);
  }
  return content_ptr;
}

SidePanelAnimationContentView* BrowserView::GetSidePanelAnimationContent() {
  return GetBrowserViewLayout()->side_panel_animation_content();
}

ContentsContainerView* BrowserView::GetActiveContentsContainerView() {
  return multi_contents_view_->GetActiveContentsContainerView();
}

ContentsContainerView* BrowserView::GetContentsContainerViewFor(
    content::WebContents* web_contents) {
  return multi_contents_view_->GetContentsContainerViewFor(web_contents);
}

std::vector<raw_ptr<ContentsContainerView, DanglingUntriaged>>
BrowserView::GetContentsContainerViews() {
  return multi_contents_view_->contents_container_views();
}

TabStrip* BrowserView::horizontal_tab_strip_for_testing() {
  if (views::IsViewClass<HorizontalTabStripRegionViewOld>(
          horizontal_tab_strip_region_view_)) {
    return static_cast<HorizontalTabStripRegionViewOld*>(
               horizontal_tab_strip_region_view_)
        ->tab_strip();
  }
  return nullptr;
}

views::View* BrowserView::contents_container() {
  return multi_contents_view_;
}

TabStripRegionView* BrowserView::tab_strip_view() const {
  auto* controller = tabs::VerticalTabStripStateController::From(browser_);
  if (vertical_tab_strip_region_view_ && controller &&
      controller->ShouldDisplayVerticalTabs()) {
    return vertical_tab_strip_region_view_.get();
  }

  return horizontal_tab_strip_region_view_.get();
}

ContentsWebView* BrowserView::contents_web_view_for_testing() {
  return static_cast<ContentsWebView*>(GetContentsView());
}

views::LabelButton* BrowserView::GetGlicButton() {
  auto* controller = tabs::VerticalTabStripStateController::From(browser_);
  if ((vertical_tab_strip_region_view_ && controller &&
       controller->ShouldDisplayVerticalTabs()) ||
      base::FeatureList::IsEnabled(features::kGlicHorizontalTabToolbarButton)) {
    return toolbar()->GetGlicButton();
  }

  return BrowserElementsViews::From(browser_.get())
      ->GetViewAs<views::LabelButton>(kGlicButtonElementId);
}

TabSearchBubbleHost* BrowserView::GetTabSearchBubbleHost() {
  return tab_search_bubble_host_.get();
}

ExclusiveAccessBubbleViews* BrowserView::GetExclusiveAccessBubble() {
  return exclusive_access_context_->exclusive_access_bubble();
}

ExclusiveAccessBubbleViewsContext*
BrowserView::GetExclusiveAccessBubbleViewsContextForTesting() {
  return exclusive_access_context_.get();
}

bool BrowserView::GetTabStripVisible() const {
  if (!ShouldDrawTabStrip()) {
    return false;
  }

  // In non-fullscreen the tabstrip should always be visible.
  auto* const immersive_mode_controller =
      ImmersiveModeController::From(browser());
  if (!immersive_mode_controller || !immersive_mode_controller->IsEnabled()) {
    return true;
  }

  return immersive_mode_controller->IsRevealed();
}

bool BrowserView::ShouldDrawTabStrokes() const {
#if BUILDFLAG(IS_CHROMEOS)
  return false;
#else   // BUILDFLAG(IS_CHROMEOS)

  if (web_app::AppBrowserController::From(browser()) &&
      !web_app::AppBrowserController::From(browser())->has_tab_strip()) {
    // Web apps only draw strokes when there is a TabStrip.
    return false;
  }

  if (ShouldDrawVerticalTabStrip()) {
    // Strokes are not drawn in VerticalTabs.
    return false;
  }

  bool using_system_theme = false;
  if (GetProfile()) {
    auto* theme_service = ThemeServiceFactory::GetForProfile(GetProfile());
    using_system_theme =
        theme_service->IsSystemThemeDistinctFromDefaultTheme() &&
        theme_service->UsingSystemTheme();
  }

  if (!using_system_theme) {
    // Strokes are only supported for system themes.
    return false;
  }

  // The tabstrip normally avoids strokes and relies on the active tab
  // contrasting sufficiently with the frame background.  When there isn't
  // enough contrast, fall back to a stroke.  Always compute the contrast ratio
  // against the active frame color, to avoid toggling the stroke on and off as
  // the window activation state changes.
  constexpr float kMinimumContrastRatioForOutlines = 1.3f;
  const SkColor background_color = TabStyle::Get()->GetTabBackgroundColor(
      TabStyle::TabSelectionState::kActive, /*hovered=*/false,
      /*frame_active=*/true, GetColorProvider());
  const SkColor frame_color =
      GetFrameView()->GetFrameColor(BrowserFrameActiveState::kActive);
  const float contrast_ratio =
      color_utils::GetContrastRatio(background_color, frame_color);
  return contrast_ratio < kMinimumContrastRatioForOutlines;
#endif  // !BUILDFLAG(IS_CHROMEOS)
}

bool BrowserView::ShouldDrawTabStrip() const {
  // Return false if this window does not normally display a tabstrip or if the
  // tabstrip is currently hidden, e.g. because we're in fullscreen.
  if (!WindowFeatureController::From(browser_)->SupportsWindowFeature(
          WindowFeatureController::WindowFeature::kFeatureTabStrip)) {
    return false;
  }

  // Return false if the tabstrip has not yet been created (by InitViews()),
  // since callers may otherwise try to access it.
  // Under the TabStripUnification feature, we only initialize the tab strip
  // region view that is active (horizontal or vertical). When the feature is
  // disabled, the horizontal tab strip is created unconditionally.
  if (base::FeatureList::IsEnabled(tabs::kTabStripUnification)) {
    const auto* controller =
        tabs::VerticalTabStripStateController::From(browser_);
    const bool displays_vertical_tabs =
        controller && controller->ShouldDisplayVerticalTabs() &&
        browser_->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;

    if (displays_vertical_tabs) {
      return vertical_tab_strip_region_view_ &&
             vertical_tab_strip_region_view_->GetTabStripView() != nullptr;
    }

    return horizontal_tab_strip_region_view_ &&
           horizontal_tab_strip_region_view_->GetTabStripView() != nullptr;
  }

  return horizontal_tab_strip_region_view_->GetTabStripView() != nullptr;
}

bool BrowserView::ShouldDrawVerticalTabStrip() const {
  auto* controller = tabs::VerticalTabStripStateController::From(browser_);
  return ShouldDrawTabStrip() && controller &&
         controller->ShouldDisplayVerticalTabs() &&
         browser_->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
}

bool BrowserView::ShouldDrawWebAppFrameToolbar() const {
  return !IsUnframedModeEnabled() &&
         GetFrameView()->ShouldShowWebAppFrameToolbar();
}

bool BrowserView::IsVerticalTabStripCollapsed() const {
  if (auto* const controller =
          tabs::VerticalTabStripStateController::From(browser_)) {
    return controller->IsCollapsed();
  }
  return false;
}

bool BrowserView::GetIncognito() const {
  return browser_->GetProfile()->IsIncognitoProfile();
}

bool BrowserView::GetEnterpriseIsolatedMode() const {
  return browser_->GetProfile()->IsEnterpriseIsolatedModeProfile();
}

bool BrowserView::GetGuestSession() const {
  return browser_->GetProfile()->IsGuestSession();
}

bool BrowserView::GetRegularOrGuestSession() const {
  return profiles::IsRegularOrGuestSession(browser_.get());
}

bool BrowserView::GetAccelerator(int cmd_id,
                                 ui::Accelerator* accelerator) const {
  // Different command IDs are used for the task manager for telemetry
  // purpose. Map thees commands to the Task Manager shortcut ID.
  if (cmd_id == IDC_TASK_MANAGER || cmd_id == IDC_TASK_MANAGER_APP_MENU ||
      cmd_id == IDC_TASK_MANAGER_CONTEXT_MENU ||
      cmd_id == IDC_TASK_MANAGER_MAIN_MENU) {
    cmd_id = IDC_TASK_MANAGER_SHORTCUT;
  }

#if BUILDFLAG(IS_MAC)
  // On macOS, most accelerators are defined in MainMenu.xib and are user
  // configurable. Furthermore, their values and enabled state depends on the
  // key window. Views code relies on a static mapping that is not dependent on
  // the key window. Thus, we provide the default Mac accelerator for each
  // CommandId, which is static. This may be inaccurate, but is at least
  // sufficiently well defined for Views to use.
  if (GetDefaultMacAcceleratorForCommandId(cmd_id, accelerator)) {
    return true;
  }
#else
  // We retrieve the accelerator information for standard accelerators
  // for cut, copy and paste.
  if (GetStandardAcceleratorForCommandId(cmd_id, accelerator)) {
    return true;
  }
#endif
  // Else, we retrieve the accelerator information from the accelerator table.
  for (const auto& it : accelerator_table_) {
    if (it.second == cmd_id) {
      *accelerator = it.first;
      return true;
    }
  }
  return false;
}

bool BrowserView::IsAcceleratorRegistered(const ui::Accelerator& accelerator) {
  return accelerator_table_.find(accelerator) != accelerator_table_.end();
}

WebContents* BrowserView::GetActiveWebContents() {
  return browser_->GetTabStripModel()->GetActiveWebContents();
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
std::u16string BrowserView::GetInstalledAppAddressForDisplay() const {
  auto* contents = browser_->GetTabStripModel()->GetActiveWebContents();
  return contents ? magican::InstalledAppAddressForDisplay(*contents)
                  : std::u16string();
}
#endif

bool BrowserView::GetSupportsTabStrip() const {
  return WindowFeatureController::From(browser_)->CanSupportWindowFeature(
      WindowFeatureController::WindowFeature::kFeatureTabStrip);
}

bool BrowserView::GetIsNormalType() const {
  return browser_->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
}

bool BrowserView::GetIsWebAppType() const {
  return web_app::AppBrowserController::IsWebApp(browser_.get());
}

bool BrowserView::GetIsFloatingType() const {
  return browser_->GetType() == BrowserWindowInterface::Type::TYPE_FLOATING;
}

bool BrowserView::GetIsPictureInPictureType() const {
  return DesktopBrowserWindowCapabilities::IsDocumentPictureInPicture(
      browser_.get());
}

std::optional<blink::mojom::PictureInPictureWindowOptions>
BrowserView::GetDocumentPictureInPictureOptions() const {
  return BrowserInitState::From(&*browser_)->create_params().pip_options;
}

bool BrowserView::GetTopControlsSlideBehaviorEnabled() const {
  return top_controls_slide_controller_ &&
         top_controls_slide_controller_->IsEnabled();
}

float BrowserView::GetTopControlsSlideBehaviorShownRatio() const {
  if (top_controls_slide_controller_) {
    return top_controls_slide_controller_->GetShownRatio();
  }

  return 1.f;
}

views::Widget* BrowserView::GetWidgetForAnchoring() {
#if BUILDFLAG(IS_MAC)
  if (WindowFeatureController::From(browser())->UsesImmersiveFullscreenMode()) {
    return IsFullscreen() ? overlay_widget_.get() : GetWidget();
  }
#endif
  return GetWidget();
}

bool BrowserView::IsInSplitView() const {
  return multi_contents_view_->IsInSplitView();
}

void BrowserView::OnVerticalTabStripModeChanged(
    tabs::VerticalTabStripStateController* controller) {
  // Clear selection model
  if (auto* active_tab = browser_->GetTabStripModel()->GetActiveTab()) {
    tabs::TabStripModelSelectionState selection_state(
        browser_->GetTabStripModel());
    selection_state.SetActiveTab(active_tab);
    selection_state.SetAnchorTab(active_tab);
    selection_state.set_focused_group(
        browser_->GetTabStripModel()->GetFocusedGroup());
    browser_->GetTabStripModel()->SetSelectionFromModel(
        std::move(selection_state));
  }

  if (left_loom_input_) {
    left_loom_input_->Dismiss(/*restore_focus=*/false);
  }
  if (controller->ShouldDisplayVerticalTabs()) {
    horizontal_tab_strip_region_view_->ResetTabStrip();
    vertical_tab_strip_region_view_->InitializeTabStrip();
  } else {
    vertical_tab_strip_region_view_->ResetTabStrip();
    horizontal_tab_strip_region_view_->InitializeTabStrip();
  }

  if (left_loom_coordinator_) {
    left_loom_coordinator_->SetTabsEnabled(
        controller->ShouldDisplayVerticalTabs(),
        controller->GetPreferredCollapsed());
    RestoreLeftLoomDock();
    UpdateLeftLoomTabCollapse();
  }

  GetFrameView()->OnTabStripStateChanged();

  UpdateTabSearchBubbleHost();
  InvalidateLayout();
}

void BrowserView::OnLeftLoomDocumentEvent(
    magican::LeftLoomDocumentEvent event) {
#if BUILDFLAG(IS_MAC)
  if (magican_account_chrome_hidden_) {
    return;
  }
#endif
  using Event = magican::LeftLoomDocumentEvent;
  using Loom = magican::LeftLoomCoordinator;
  auto* controller = tabs::VerticalTabStripStateController::From(browser_);
  switch (event) {
    case Event::kLiteDisplayMode:
    case Event::kWorkDisplayMode:
    case Event::kPowerDisplayMode: {
      const auto previous_policy = left_loom_rail_policy_;
      left_loom_rail_policy_ =
          event == Event::kLiteDisplayMode ? LeftLoomRailPolicy::kLite
          : event == Event::kPowerDisplayMode
              ? LeftLoomRailPolicy::kPower
              : LeftLoomRailPolicy::kWork;
      if (previous_policy != LeftLoomRailPolicy::kLite &&
          left_loom_rail_policy_ == LeftLoomRailPolicy::kLite) {
        lite_loom_expanded_ = false;
        if (left_loom_input_) {
          left_loom_input_->Dismiss(/*restore_focus=*/false);
        }
      }
      if (vertical_tab_strip_region_view_) {
        vertical_tab_strip_region_view_->SetMagicanTabOverviewVisible(
            left_loom_rail_policy_ != LeftLoomRailPolicy::kLite);
      }
      // Lite keeps real tabs available. When Work adds its surrounding
      // structure, the visible horizontal strip arrives from its own edge.
      auto* strip = horizontal_tab_strip_region_view_.get();
      const bool entering_work = previous_policy == LeftLoomRailPolicy::kLite &&
          left_loom_rail_policy_ != LeftLoomRailPolicy::kLite;
      if (strip && magican_tab_strip_arrival_layer_ && strip->layer() &&
          left_loom_rail_policy_ == LeftLoomRailPolicy::kLite) {
        strip->layer()->GetAnimator()->AbortAllAnimations();
        strip->layer()->SetTransform(gfx::Transform());
      }
      if (entering_work && strip && strip->IsDrawn() &&
          (!strip->layer() || magican_tab_strip_arrival_layer_)) {
        namespace motion = magican::motion;
        const auto level = motion::MotionLevelFor(GetProfile()->GetPrefs());
        if (level != motion::Level::kStill) {
          if (!strip->layer()) {
            strip->SetPaintToLayer();
            strip->layer()->SetFillsBoundsOpaquely(false);
            magican_tab_strip_arrival_layer_ = true;
          }
          strip->layer()->GetAnimator()->AbortAllAnimations();
          const bool calm = level == motion::Level::kCalm;
          const int distance = calm ? motion::kRisePremium : motion::kRise;
          gfx::Transform start;
          start.Translate(0, -distance);
          strip->layer()->SetTransform(start);
          views::AnimationBuilder builder;
          auto* block = &builder.Once();
          if (calm) {
            block->SetDuration(motion::kDurBase)
                .SetTransform(strip, gfx::Transform(), gfx::Tween::EASE_OUT_3);
          } else {
            constexpr motion::LinearStop kStops[] = {
                {0.08, 0.12}, {0.20, 0.45}, {0.34, 0.80},
                {0.48, 0.97}, {0.62, 1.01}, {1.00, 1.00}};
            base::TimeDelta elapsed;
            for (const auto& stop : kStops) {
              const auto end = motion::kDurSlow * stop.x;
              gfx::Transform pose;
              pose.Translate(0, distance * (stop.y - 1));
              block->SetDuration(end - elapsed).SetTransform(strip, pose);
              elapsed = end;
              if (end < motion::kDurSlow) block = &block->Then();
            }
          }
        }
      }
      return;
    }
    case Event::kFullMotion:
    case Event::kCalmMotion:
    case Event::kStillMotion:
      if (event == Event::kStillMotion && magican_tab_strip_arrival_layer_ &&
          horizontal_tab_strip_region_view_ &&
          horizontal_tab_strip_region_view_->layer()) {
        auto* layer = horizontal_tab_strip_region_view_->layer();
        layer->GetAnimator()->AbortAllAnimations();
        layer->SetTransform(gfx::Transform());
      }
      if (left_loom_input_) {
        const auto motion = event == Event::kFullMotion ? Loom::Motion::kFull
                            : event == Event::kCalmMotion
                                ? Loom::Motion::kCalm
                                : Loom::Motion::kStill;
        left_loom_input_->UpdateMotion(motion);
      }
      return;
    case Event::kReady: {
      left_loom_coordinator_->SetLoomLoading(false);
      left_loom_coordinator_->SetLoomAvailable(
          true, controller && controller->GetPreferredCollapsed());
      left_loom_dock_chosen_ = RestoreLeftLoomDock();
      if (!left_loom_dock_chosen_ ||
          left_loom_rail_policy_ == LeftLoomRailPolicy::kPower) {
        if (auto* active = GetActiveWebContents()) {
          ApplyLeftLoomDefault(active->GetLastCommittedURL());
        }
      }
      break;
    }
    case Event::kLoading:
    case Event::kUnavailable:
      left_loom_coordinator_->SetLoomLoading(event == Event::kLoading);
      if (left_loom_input_) {
        left_loom_input_->Dismiss(/*restore_focus=*/false);
      }
      left_loom_coordinator_->SetLoomAvailable(
          false, controller && controller->GetPreferredCollapsed());
      left_loom_dock_chosen_ = false;
      break;
    case Event::kExpand:
    case Event::kShortcutExpand:
    case Event::kToggle:
    case Event::kFold: {
      if (!left_loom_coordinator_->loom_available() ||
          TabDragController::IsActive() ||
          (controller && controller->IsResizing())) {
        return;
      }
      const bool was_open = left_loom_coordinator_->IsLoomDocked();
      const bool panel_on_left = IsMagicanPanelOnLeft();
      const bool expand =
          event == Event::kExpand || event == Event::kShortcutExpand ||
          (event == Event::kToggle && (!was_open || panel_on_left));
      if (expand && !panel_on_left &&
          !(event == Event::kShortcutExpand
                ? CanFitLoomForShortcut()
                : left_loom_coordinator_->CanOpenLoom(
                      LeftLoomPageBudgetWidth(),
                      tabs::kVerticalTabStripUncollapsedMaxWidth))) {
        return;
      }
      const int dock_width = left_loom_coordinator_->IsLoomPeeking()
                                 ? Loom::kFoldedWidth
                                 : left_loom_rail_->width();
      const bool loom_blocked_by_panel = expand && panel_on_left;
      if (expand && !loom_blocked_by_panel && !was_open &&
          vertical_tab_strip_region_view_ &&
          vertical_tab_strip_region_view_->GetVisible()) {
        // The dock switch uses the strip's own suppression. Settle its peek
        // before Dismiss can take the lock used for Escape and click-away.
        vertical_tab_strip_region_view_->DismissHoverForCompanionRail();
      }
      if (left_loom_input_) {
        left_loom_input_->Dismiss(/*restore_focus=*/false,
                                  /*for_dock_change=*/true);
      }
      if (loom_blocked_by_panel) {
        left_loom_move_panel_->RequestFocus();
        return;
      }
      left_loom_coordinator_->RequestLoomExpansion(expand);
      RememberLeftLoomDock();
      if (left_loom_input_ && !left_loom_resize_start_ &&
          left_loom_coordinator_->IsLoomDocked() != was_open) {
        left_loom_input_->AnimateDockFrom(dock_width, /*opening=*/expand);
      }
      break;
    }
  }
  UpdateLeftLoomTabCollapse();
  InvalidateLayout();
  if (event == Event::kReady) {
    MaybeHandoffStandaloneLoom();
  }
}

void BrowserView::MaybeHandoffStandaloneLoom() {
  if (!HasReadyLeftLoom() || !GetWidget() || !GetWidget()->IsActive()) {
    return;
  }
  auto* contents = GetActiveWebContents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  if (!frame || !frame->IsActive() || frame->IsErrorDocument() ||
      contents->GetController().GetPendingEntry()) {
    return;
  }
  const GURL& url = frame->GetLastCommittedURL();
  // Keep explicit legacy deep links viable. In particular, /loom?thread=...
  // filters a room and must not land on an unfiltered rail.
  if (!chrome::IsPackagedMagicanUiUrl(url) || url.path() != "/loom" ||
      url.has_query() || url.has_ref()) {
    return;
  }

  // The same handoff can be triggered by a navigation, activation or the
  // separate rail document becoming ready. Let those callbacks unwind first.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE,
      base::BindOnce(
          [](base::WeakPtr<BrowserView> view, content::WeakDocumentPtr document,
             int64_t navigation_id, GURL standalone) {
            auto* frame = document.AsRenderFrameHostIfValid();
            auto* contents =
                frame ? content::WebContents::FromRenderFrameHost(frame)
                      : nullptr;
            if (!view || !contents || !frame->IsActive() ||
                frame->GetNavigationId() != navigation_id ||
                frame->GetLastCommittedURL() != standalone ||
                contents->GetPrimaryMainFrame() != frame ||
                view->GetActiveWebContents() != contents ||
                contents->GetController().GetPendingEntry() ||
                view->browser()->IsDeleteScheduled() || !view->GetWidget() ||
                !view->GetWidget()->IsActive() ||
                view->IsMagicanPanelOnLeft() || TabDragController::IsActive()) {
              return;
            }
            if (view->FocusLeftLoom() != LeftLoomFocusResult::kShown) {
              return;
            }
            view->GetWidget()->LayoutRootViewIfNecessary();
            if (!view->left_loom_rail_->IsDrawn()) {
              return;
            }
            view->left_loom_rail_->RequestFocus();
            content::NavigationController::LoadURLParams replacement(
                GURL("magican://feed"));
            replacement.should_replace_current_entry = true;
            contents->GetController().LoadURLWithParams(replacement);
          },
          weak_ptr_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
          frame->GetNavigationId(), url));
}

bool BrowserView::RestoreLeftLoomDock() {
  const auto* init = BrowserInitState::From(browser_);
  const bool restored =
      init && left_loom_coordinator_->RestoreDock(init->left_loom_dock());
  // Restore Tabs normally. Entering Lite folds Loom without persisting an
  // automatic fold over the user's dock choice for Work.
  if (left_loom_rail_policy_ == LeftLoomRailPolicy::kLite &&
      left_loom_coordinator_->loom_open() != lite_loom_expanded_) {
    left_loom_coordinator_->RequestLoomExpansion(lite_loom_expanded_);
  }
  return restored;
}

void BrowserView::SetMagicanTabsQuiet(bool quiet) {
  browser_->GetTabStripModel()->SetMagicanTabsQuiet(quiet);
  if (auto* service =
          SessionServiceFactory::GetForProfileIfExisting(GetProfile())) {
    service->AddWindowExtraData(browser_->GetSessionID(),
                                TabStripModel::kMagicanTabsQuietSessionKey,
                                quiet ? "1" : "0");
  }
  InvalidateLayout();
}

void BrowserView::RememberLeftLoomDock() {
  left_loom_dock_chosen_ = true;
  if (left_loom_rail_policy_ == LeftLoomRailPolicy::kLite) {
    lite_loom_expanded_ = left_loom_coordinator_->loom_open();
  }
  auto* init = BrowserInitState::From(browser_);
  if (!init) {
    return;
  }
  init->SetLeftLoomDock(left_loom_coordinator_->DockForSession());
  if (auto* service =
          SessionServiceFactory::GetForProfileIfExisting(GetProfile())) {
    service->AddWindowExtraData(browser_->GetSessionID(),
                                BrowserInitState::kLeftLoomDockKey,
                                init->left_loom_dock());
  }
}

void BrowserView::ApplyLeftLoomDefault(const GURL& active_url) {
  if (!left_loom_coordinator_ || !left_loom_coordinator_->loom_available()) {
    return;
  }
  // Navigation in Lite leaves both rails as the user arranged them.
  if (left_loom_rail_policy_ == LeftLoomRailPolicy::kLite) {
    return;
  }
  // A chosen dock sticks for Work. Power keeps asking for both rails.
  if (left_loom_rail_policy_ != LeftLoomRailPolicy::kPower &&
      left_loom_dock_chosen_) {
    return;
  }
  const bool home =
      (active_url.SchemeIs("chrome") &&
       (active_url.host() == "newtab" || active_url.host() == "new-tab-page")) ||
      (chrome::IsPackagedMagicanUiUrl(active_url) &&
       (active_url.path() == "/home" || active_url.path() == "/feed"));
  const auto previous = left_loom_coordinator_->dock();
  if (left_loom_rail_policy_ == LeftLoomRailPolicy::kPower) {
    left_loom_coordinator_->RequestLoomExpansion(true);
    left_loom_coordinator_->RequestTabsCollapse(false);
  } else {
    left_loom_coordinator_->RequestLoomExpansion(home);
    left_loom_coordinator_->RequestTabsCollapse(home);
  }
  if (left_loom_coordinator_->dock() != previous) {
    UpdateLeftLoomTabCollapse();
    InvalidateLayout();
  }
}

bool BrowserView::IsMagicanPanelOnLeft() const {
  auto* side_panel_ui = SidePanelUI::From(browser_);
  return side_panel_ui && side_panel_ &&
         side_panel_->HasVisibleLayoutColumn() &&
         !side_panel_->IsRightAligned() &&
         side_panel_ui->GetCurrentEntryId() == SidePanelEntryId::kMagican;
}

void BrowserView::MoveMagicanPanelRight() {
  if (!left_loom_coordinator_->loom_available() || !IsMagicanPanelOnLeft()) {
    return;
  }
  {
    ScopedDictPrefUpdate alignment(GetProfile()->GetPrefs(),
                                   prefs::kSidePanelAlignmentOverrides);
    alignment->Set(SidePanelEntryIdToString(SidePanelEntryId::kMagican), true);
  }
  FocusLeftLoom();
}

bool BrowserView::DismissLeftRailPeekForEscape() {
  return left_loom_input_ && left_loom_coordinator_->loom_available() &&
         left_loom_input_->Dismiss(/*restore_focus=*/true);
}

void BrowserView::OpenLeftLoomPeekForTesting() {
  left_loom_input_->OpenLoomPeek();
}

void BrowserView::MoveLeftRailPointerForTesting(
    const gfx::Point& point_in_screen) {
  left_loom_input_->OnPointerEvent(ui::EventType::kMouseMoved, point_in_screen);
}

void BrowserView::OnLeftRailMouseMoved(const ui::MouseEvent& event) {
  if (vertical_tab_strip_region_view_) {
    vertical_tab_strip_region_view_->OnRootMouseMoved(event);
  }
}

void BrowserView::OnVerticalTabsPeekOpened() {
  if (left_loom_input_ && left_loom_coordinator_->loom_available()) {
    left_loom_input_->RememberPeekFocus();
  }
}

std::optional<base::TimeDelta> BrowserView::LeftRailAnimationDuration(
    bool peek) const {
  using Motion = magican::LeftLoomCoordinator::Motion;
  Motion motion = Motion::kFull;
  if (left_loom_coordinator_ && left_loom_coordinator_->loom_available()) {
    motion = left_loom_coordinator_->motion();
  } else {
    const Profile* profile = GetProfile();
    if (!profile || !profile->IsRegularProfile() || profile->IsOffTheRecord() ||
        browser_->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
      return std::nullopt;
    }
    // The tabs remain available when the Loom document is absent. Use the
    // saved reduced-motion choice in that window too.
    using magican::motion::Level;
    switch (magican::motion::MotionLevelFor(profile->GetPrefs())) {
      case Level::kFull:
        return std::nullopt;
      case Level::kCalm:
        motion = Motion::kCalm;
        break;
      case Level::kStill:
        motion = Motion::kStill;
        break;
    }
  }
  if (motion == Motion::kStill || gfx::Animation::PrefersReducedMotion() ||
      !gfx::Animation::ShouldRenderRichAnimation()) {
    return base::TimeDelta();
  }
  if (motion == Motion::kCalm) {
    return base::Milliseconds(peek ? 100 : 160);
  }
  // Panels slide on the 320 ms settle token; peeks use the 180 ms quick token.
  return peek ? magican::motion::kDurQuick : magican::motion::kDurBase;
}

BrowserView::LeftLoomFocusResult BrowserView::FocusLeftLoom() {
  return FocusLeftLoomImpl(/*from_shortcut=*/false);
}

bool BrowserView::CanFitLoomForShortcut() const {
  return left_loom_coordinator_->CanFitLoomBesideFoldedTabs(
      LeftLoomPageBudgetWidth(), tabs::kVerticalTabStripCollapsedWidth);
}

bool BrowserView::CanShowLoomPeekPopup() const {
#if BUILDFLAG(IS_MAC)
  if (magican_account_chrome_hidden_) {
    return false;
  }
#endif
  return HasLeftLoomShortcut() && !HasReadyLeftLoom() && !IsFullscreen() &&
         !IsMagicanPanelOnLeft() && width() > 0 && !CanFitLoomForShortcut();
}

BrowserView::LeftLoomFocusResult BrowserView::FocusLeftLoomImpl(
    bool from_shortcut) {
  if (!left_loom_coordinator_ || !left_loom_coordinator_->loom_available()) {
    return LeftLoomFocusResult::kHostUnavailable;
  }
  if (!left_loom_rail_) {
    return LeftLoomFocusResult::kCannotShowNow;
  }
  if (IsFullscreen() && !IsToolbarVisible()) {
    GetViewAccessibility().AnnounceText(u"Loom is hidden in this window.");
    return LeftLoomFocusResult::kCannotShowNow;
  }
  if (!IsLeftLoomRailReserved()) {
    if (left_loom_coordinator_->IsLoomPeeking() &&
        left_loom_rail_->GetVisible()) {
      left_loom_rail_->RequestFocus();
      return LeftLoomFocusResult::kShown;
    }
    auto* widget = GetWidget();
    if (IsFullscreen() || !widget || !left_loom_input_ ||
        !left_loom_input_->OpenLoomPeek(/*allow_unreserved=*/true)) {
      return LeftLoomFocusResult::kCannotShowNow;
    }
    // Apply the first overlay frame before requesting keyboard focus on a
    // WebView that was hidden because it had no reservation.
    widget->LayoutRootViewIfNecessary();
    if (!left_loom_rail_->GetVisible()) {
      left_loom_input_->Dismiss(/*restore_focus=*/false);
      return LeftLoomFocusResult::kCannotShowNow;
    }
    left_loom_rail_->RequestFocus();
    return LeftLoomFocusResult::kShown;
  }
  if (IsMagicanPanelOnLeft() && left_loom_move_panel_->GetVisible()) {
    left_loom_move_panel_->RequestFocus();
    return LeftLoomFocusResult::kShown;
  }
  using Event = magican::LeftLoomDocumentEvent;
  const bool can_open = from_shortcut
                            ? CanFitLoomForShortcut()
                            : left_loom_coordinator_->CanOpenLoom(
                                  LeftLoomPageBudgetWidth(),
                                  tabs::kVerticalTabStripUncollapsedMaxWidth);
  if (can_open) {
    OnLeftLoomDocumentEvent(from_shortcut ? Event::kShortcutExpand
                                          : Event::kExpand);
  } else if (!left_loom_coordinator_->IsLoomPeeking() &&
             (!left_loom_input_ || !left_loom_input_->OpenLoomPeek())) {
    return LeftLoomFocusResult::kCannotShowNow;
  }
  left_loom_rail_->RequestFocus();
  return LeftLoomFocusResult::kShown;
}

bool BrowserView::OpenLoomRoom(const std::string& session,
                               const std::string& thread) {
  if (!magican::IsValidLeftLoomRoom(session, thread) ||
      FocusLeftLoom() != LeftLoomFocusResult::kShown || !left_loom_rail_) {
    return false;
  }
  return magican::FocusLeftLoomRoom(*left_loom_rail_, session, thread);
}

// static
bool BrowserView::ShouldUseLoomFallback(LeftLoomFocusResult result) {
  return result == LeftLoomFocusResult::kHostUnavailable;
}

bool BrowserView::CanReplyFromComposer(
    const content::WebContents& contents) const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return composer_ready_ && composer_bar_ && composer_bar_->IsDrawn() &&
         &contents == browser_->GetTabStripModel()->GetActiveWebContents();
#else
  return false;
#endif
}

bool BrowserView::IsLeftLoomRailReserved() const {
  // A loading placeholder reserves geometry only. Callers can still offer
  // their fallback controls until the Loom document is available.
  return HasReadyLeftLoom() && left_loom_coordinator_->has_reserved_width() &&
         left_loom_rail_->GetVisible();
}

bool BrowserView::HasReadyLeftLoom() const {
  return left_loom_rail_ && left_loom_coordinator_ &&
         left_loom_coordinator_->loom_available();
}

void BrowserView::OnLeftLoomTabCollapseRequested(bool collapse) {
  if (left_loom_input_ &&
      (!collapse || left_loom_coordinator_->IsLoomPeeking())) {
    left_loom_input_->Dismiss(/*restore_focus=*/false,
                              /*for_dock_change=*/true);
  }
  left_loom_coordinator_->RequestTabsCollapse(collapse);
  if (left_loom_coordinator_->loom_available()) {
    RememberLeftLoomDock();
  }
  UpdateLeftLoomTabCollapse();
  InvalidateLayout();
}

int BrowserView::LeftLoomPageBudgetWidth() const {
  if (!side_panel_ || !side_panel_->HasVisibleLayoutColumn()) {
    return width();
  }
  return width() - side_panel_->GetPreferredSize().width() -
         GetLayoutConstant(LayoutConstant::kSidePanelInset);
}

void BrowserView::UpdateLeftLoomTabCollapse() {
  auto* controller = tabs::VerticalTabStripStateController::From(browser_);
  if (controller) {
    left_loom_coordinator_->SetTabsEnabled(
        controller->ShouldDisplayVerticalTabs(),
        controller->GetPreferredCollapsed());
  }
  const int page_budget_width = LeftLoomPageBudgetWidth();
  left_loom_coordinator_->UpdatePageBudget(
      page_budget_width, tabs::kVerticalTabStripCollapsedWidth,
      tabs::kVerticalTabStripUncollapsedMaxWidth);
  if (left_loom_rail_) {
    magican::SetLeftLoomDocumentDockState(
        *left_loom_rail_, left_loom_coordinator_->IsLoomDocked(),
        left_loom_coordinator_->LoomPinWidthShortfall(
            page_budget_width, tabs::kVerticalTabStripUncollapsedMaxWidth));
  }
  if (controller) {
    controller->SetCompanionRailCollapsed(
        (!IsFullscreen() || IsToolbarVisible()) &&
        left_loom_coordinator_->ShouldFoldTabs());
    controller->SetCompanionRailPinWidthShortfall(
        (!IsFullscreen() || IsToolbarVisible())
            ? left_loom_coordinator_->TabsPinWidthShortfall(
                  page_budget_width, tabs::kVerticalTabStripUncollapsedMaxWidth)
            : 0);
    controller->SetCompanionRailMaxWidth(
        controller->ShouldDisplayVerticalTabs() &&
                (!IsFullscreen() || IsToolbarVisible())
            ? left_loom_coordinator_->MaxTabsWidthForPage(page_budget_width)
            : 0);
  }
}

void BrowserView::OnResize(int resize_amount, bool done_resizing) {
  using Loom = magican::LeftLoomCoordinator;
  if (!left_loom_rail_ || !left_loom_coordinator_->loom_available()) {
    left_loom_resize_start_.reset();
    return;
  }
  if (!left_loom_resize_start_) {
    left_loom_resize_start_ = left_loom_rail_->width();
  }
  const int width = *left_loom_resize_start_ + resize_amount;
  constexpr int kSnapWidth = (Loom::kFoldedWidth + Loom::kMinOpenWidth) / 2;
  if (width >= kSnapWidth) {
    int tabs_extra = 0;
    if (auto* controller = tabs::VerticalTabStripStateController::From(browser_);
        controller && controller->ShouldDisplayVerticalTabs() &&
        !controller->IsCollapsed() && vertical_tab_strip_region_view_) {
      tabs_extra = std::max(0, vertical_tab_strip_region_view_->width() -
                                   tabs::kVerticalTabStripCollapsedWidth);
    }
    const int max_width = std::clamp(
        left_loom_coordinator_->MaxLoomWidthForPage(
            LeftLoomPageBudgetWidth() - tabs_extra,
            tabs::kVerticalTabStripCollapsedWidth),
        Loom::kMinOpenWidth, Loom::kMaxOpenWidth);
    left_loom_coordinator_->SetPreferredWidth(
        std::min(width, max_width));
    if (!left_loom_coordinator_->loom_open()) {
      OnLeftLoomDocumentEvent(magican::LeftLoomDocumentEvent::kExpand);
    }
    InvalidateLayout();
  }
  if (!done_resizing) {
    return;
  }
  left_loom_resize_start_.reset();
  PrefService* prefs = GetProfile()->GetPrefs();
  if (width < kSnapWidth) {
    left_loom_coordinator_->SetPreferredWidth(
        prefs->GetInteger(prefs::kMagicanLeftLoomWidth));
    OnLeftLoomDocumentEvent(magican::LeftLoomDocumentEvent::kFold);
  } else {
    prefs->SetInteger(prefs::kMagicanLeftLoomWidth,
                      left_loom_coordinator_->preferred_width());
  }
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, BrowserWindow implementation:

void BrowserView::Show() {
  // Attempts to show closed windows should no-op.
  if (browser_widget_->IsClosed()) {
    return;
  }

  if (auto* manager = InitialWebUIManager::From(browser())) {
    if (manager->RequestDeferShow(base::BindOnce(
            &BrowserView::Show, weak_ptr_factory_.GetWeakPtr()))) {
      return;
    }
  }

#if !BUILDFLAG(IS_WIN) && !BUILDFLAG(IS_CHROMEOS)
  // The Browser associated with this browser window must become the active
  // browser at the time |Show()| is called. This is the natural behavior under
  // Windows and Chrome OS, but other platforms will not trigger
  // OnWidgetActivationChanged() until we return to the runloop. Therefore any
  // calls to Browser::GetLastActive() will return the wrong result if we do not
  // explicitly set it here.
  BrowserActiveStateManager::From(browser())->DidBecomeActive();
#endif

  // If the window is already visible, just activate it.
  if (browser_widget_->IsVisible()) {
    browser_widget_->Activate();
    return;
  }

  // Only set |restore_focus_on_activation_| when it is not set so that restore
  // focus on activation only happen once for the very first Show() call.
  if (!restore_focus_on_activation_.has_value()) {
    restore_focus_on_activation_ = true;
  }

  if (base::FeatureList::IsEnabled(features::kArtificialUIDelay)) {
    base::PlatformThread::Sleep(features::kViewsUIDelayDuration.Get());
  }

  // Guard against destruction by platform event handlers called during Show().
  auto weak_ptr = weak_ptr_factory_.GetWeakPtr();
  browser_widget_->Show();
  if (!weak_ptr) {
    return;
  }

  OnWindowDidShow();

  // The fullscreen transition clears out focus, but there are some cases (for
  // example, new window in Mac fullscreen with toolbar showing) where we need
  // restore it.
  if (browser_widget_->IsFullscreen() &&
      !GetFrameView()->ShouldHideTopUIInFullscreen() && GetFocusManager() &&
      !GetFocusManager()->GetFocusedView()) {
    SetFocusToLocationBar(false);
  }

#if !BUILDFLAG(IS_CHROMEOS)
  if (!accessibility_focus_highlight_) {
    accessibility_focus_highlight_ =
        std::make_unique<AccessibilityFocusHighlight>(this);
  }
#endif  // !BUILDFLAG(IS_CHROMEOS)
}

void BrowserView::ShowInactive() {
  if (!browser_widget_->IsVisible()) {
    browser_widget_->ShowInactive();
  }
}

void BrowserView::Hide() {
  browser_widget_->Hide();
}

bool BrowserView::IsVisible() const {
  return browser_widget_->IsVisible();
}

void BrowserView::SetBounds(const gfx::Rect& bounds) {
  if (BrowserWindowFullscreenController::From(browser())->IsForceFullscreen()) {
    return;
  }

  auto weak_ptr = weak_ptr_factory_.GetWeakPtr();
  exclusive_access_context_->ExitFullscreen();
  if (!weak_ptr) {
    return;
  }

  // If the BrowserFrameView has been created, give it a chance to handle the
  // BrowserWidget's bounds change.
  if (auto* const frame_view = GetFrameView()) {
    frame_view->SetFrameBounds(bounds);
  } else {
    browser_widget_->SetBounds(bounds);
  }
}

void BrowserView::Close() {
  browser_widget_->Close();
}

void BrowserView::Activate() {
  if (browser_widget_->IsClosed()) {
    // Since the activation is asynchronous, it's possible that the browser has
    // been closed before the activation is ready, in this case, we don't have
    // to continue.
    return;
  }

  if (auto* manager = InitialWebUIManager::From(browser())) {
    if (manager->RequestDeferShow(base::BindOnce(
            &BrowserView::Activate, weak_ptr_factory_.GetWeakPtr()))) {
      return;
    }
  }

#if !BUILDFLAG(IS_WIN) && !BUILDFLAG(IS_CHROMEOS)
  // Update the list managed by `BrowserList` synchronously the same way
  // `BrowserView::Show()` does.
  BrowserActiveStateManager::From(browser_)->DidBecomeActive();
#endif
  browser_widget_->Activate();
}

void BrowserView::Deactivate() {
  browser_widget_->Deactivate();
}

bool BrowserView::IsActive() const {
  return browser_widget_->IsActive();
}

void BrowserView::FlashFrame(bool flash) {
  browser_widget_->FlashFrame(flash);
}

ui::ZOrderLevel BrowserView::GetZOrderLevel() const {
  return browser_widget_->GetZOrderLevel();
}

void BrowserView::SetZOrderLevel(ui::ZOrderLevel level) {
  browser_widget_->SetZOrderLevel(level);
}

gfx::NativeWindow BrowserView::GetNativeWindow() const {
  // While the browser destruction is going on, the widget can already be gone,
  // but utility functions like BrowserCollection::FindBrowserWithWindow will
  // still call this.
  return GetWidget() ? GetWidget()->GetNativeWindow() : gfx::NativeWindow();
}

bool BrowserView::IsOnCurrentWorkspace() const {
  // In tests, the native window can be nullptr.
  gfx::NativeWindow native_win = GetNativeWindow();
  if (!native_win) {
    return true;
  }

#if BUILDFLAG(IS_CHROMEOS)
  return chromeos::DesksHelper::Get()->BelongsToActiveDesk(native_win);
#elif BUILDFLAG(IS_WIN)
  std::optional<bool> on_current_workspace =
      native_win->GetHost()->on_current_workspace();
  if (on_current_workspace.has_value()) {
    return on_current_workspace.value();
  }

  // If the window is not cloaked, it is not on another desktop because
  // windows on another virtual desktop are always cloaked.
  if (!gfx::IsWindowCloaked(native_win->GetHost()->GetAcceleratedWidget())) {
    return true;
  }

  Microsoft::WRL::ComPtr<IVirtualDesktopManager> virtual_desktop_manager;
  if (!SUCCEEDED(::CoCreateInstance(_uuidof(VirtualDesktopManager), nullptr,
                                    CLSCTX_ALL,
                                    IID_PPV_ARGS(&virtual_desktop_manager)))) {
    return true;
  }
  // If a IVirtualDesktopManager method failed, we assume the window is on
  // the current virtual desktop.
  return gfx::IsWindowOnCurrentVirtualDesktop(
             native_win->GetHost()->GetAcceleratedWidget(),
             virtual_desktop_manager) != false;
#else
  return true;
#endif  // BUILDFLAG(IS_CHROMEOS)
}

bool BrowserView::IsVisibleOnScreen() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // TODO(crbug.com/405283740): currently only works for mac and windows. See
  // comments around Widget::IsVisibleOnScreen() for more details. Eventually
  // this should work for all platforms.
  return browser_widget_->IsVisibleOnScreen();
#else
  return IsOnCurrentWorkspace();
#endif
}

void BrowserView::SetTopControlsShownRatio(content::WebContents* web_contents,
                                           float ratio) {
  if (top_controls_slide_controller_) {
    top_controls_slide_controller_->SetShownRatio(web_contents, ratio);
  }
}

bool BrowserView::DoBrowserControlsShrinkRendererSize(
    const content::WebContents* contents) const {
  return top_controls_slide_controller_ &&
         top_controls_slide_controller_->DoBrowserControlsShrinkRendererSize(
             contents);
}

ui::NativeTheme* BrowserView::GetNativeTheme() {
  return views::ClientView::GetNativeTheme();
}

const ui::ThemeProvider* BrowserView::GetThemeProvider() const {
  return views::ClientView::GetThemeProvider();
}

const ui::ColorProvider* BrowserView::GetColorProvider() const {
  return views::ClientView::GetColorProvider();
}

ui::ElementContext BrowserView::GetElementContext() {
  return views::ElementTrackerViews::GetContextForView(this);
}

int BrowserView::GetTopControlsHeight() const {
  if (top_controls_slide_controller_ &&
      top_controls_slide_controller_->IsEnabled()) {
    return top_container_->bounds().height();
  }

  // If the top controls slide feature is disabled, we must give the renderers
  // a value of 0, so as they don't get confused thinking that they need to move
  // the top controls first before the pages start scrolling.
  return 0.f;
}

void BrowserView::SetTopControlsGestureScrollInProgress(bool in_progress) {
  if (top_controls_slide_controller_) {
    top_controls_slide_controller_->SetTopControlsGestureScrollInProgress(
        in_progress);
  }
}

std::vector<StatusBubble*> BrowserView::GetStatusBubbles() {
  std::vector<StatusBubble*> status_bubbles;
  for (auto* contents_web_view : GetAllVisibleContentsWebViews()) {
    if (StatusBubble* bubble = contents_web_view->GetStatusBubble()) {
      status_bubbles.push_back(bubble);
    }
  }
  return status_bubbles;
}

void BrowserView::UpdateTitleBar() {
  browser_widget_->UpdateWindowTitle();
  if (web_app_window_title_) {
    CHECK(GetIsWebAppType(), base::NotFatalUntil::M162);
    web_app_window_title_->SetText(GetWindowTitle());
    InvalidateLayout();
  }
  if (!IsLoadingAnimationRunning() && CanChangeWindowIcon()) {
    browser_widget_->UpdateWindowIcon();
  }
}

void BrowserView::OnBookmarkBarStateChanged(
    BookmarkBar::AnimateChangeType change_type) {
  if (bookmark_bar_view_.get()) {
    BookmarkBar::State new_state = bookmark_bar_state();
    bookmark_bar_view_->SetBookmarkBarState(new_state, change_type);
  }

  if (MaybeShowBookmarkBar(GetActiveWebContents())) {
    // TODO(crbug.com/326362544): Once BrowserViewLayout extends from
    // LayoutManagerBase we should be able to remove this call as
    // LayoutManagerBase will handle invalidating layout when children are added
    // and removed.
    InvalidateLayout();
  }
}

void BrowserView::UpdateLoadingAnimations(bool is_visible) {
  const bool tabs_need_loading_ui =
      browser_->GetTabStripModel()->TabsNeedLoadingUI();
  const bool should_animate = is_visible && tabs_need_loading_ui;

  if (should_animate == IsLoadingAnimationRunning()) {
    return;
  }

  if (should_animate) {
    loading_animation_start_ = base::TimeTicks::Now();
  }

  if (!loading_animation_state_change_closure_.is_null()) {
    std::move(loading_animation_state_change_closure_).Run();
  }

  if (should_animate) {
    if (!loading_animation_timer_.IsRunning()) {
#if BUILDFLAG(IS_CHROMEOS)
      loading_animation_tracker_.emplace(
          GetWidget()->GetCompositor()->RequestNewCompositorMetricsTracker());
      loading_animation_tracker_->Start(ash::metrics_util::ForSmoothnessV3(
          base::BindRepeating(&RecordTabLoadingSmoothness)));
#endif
      static constexpr base::TimeDelta kAnimationUpdateInterval =
          base::Milliseconds(30);
      loading_animation_timer_.Start(
          FROM_HERE, kAnimationUpdateInterval, this,
          &BrowserView::LoadingAnimationTimerCallback);
    }
  } else {
    if (loading_animation_timer_.IsRunning()) {
      loading_animation_timer_.Stop();
#if BUILDFLAG(IS_CHROMEOS)
      loading_animation_tracker_->Stop();
#endif
    }
    // Loads are now complete, update the state if a task was scheduled.
    loading_animation_start_ = base::TimeTicks();
    LoadingAnimationCallback(base::TimeTicks::Now());
  }
}

void BrowserView::SetLoadingAnimationStateChangeClosureForTesting(
    base::OnceClosure closure) {
  loading_animation_state_change_closure_ = std::move(closure);
}

gfx::Point BrowserView::GetThemeOffsetFromBrowserView() const {
  gfx::Point browser_view_origin;
  const views::View* root_view = this;
  while (root_view->parent()) {
    root_view = root_view->parent();
  }
  views::View::ConvertPointToTarget(this, root_view, &browser_view_origin);
  return gfx::Point(
      -browser_view_origin.x(),
      ThemeProperties::kFrameHeightAboveTabs - browser_view_origin.y());
}

bool BrowserView::IsLoadingAnimationRunning() const {
  return !loading_animation_start_.is_null();
}

void BrowserView::OnActiveTabChanged(content::WebContents* old_contents,
                                     content::WebContents* new_contents,
                                     int index,
                                     int reason) {
  CHECK(new_contents, base::NotFatalUntil::M162);
  TRACE_EVENT0("ui", "BrowserView::OnActiveTabChanged");
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (notifiers_) {
    notifiers_->InvalidatePage();
    WatchNotifiersCapture();
  }
#endif
  views::WebView* active_contents_view = GetActiveContentsWebView();
  bool tab_change_in_split_view =
      IsTabChangeInSplitView(old_contents, new_contents);

  if (old_contents && !old_contents->IsBeingDestroyed()) {
    // We do not store the focus when closing the tab to work-around bug 4633.
    // Some reports seem to show that the focus manager and/or focused view can
    // be garbage at that point, it is not clear why.
    old_contents->StoreFocus();
  }

  WebContentsObserver::Observe(new_contents);
  ApplyLeftLoomDefault(new_contents->GetLastCommittedURL());
  MaybeHandoffStandaloneLoom();

  // If |contents_web_view| already has the correct WebContents, we can save
  // some work.  This also prevents extra events from being reported by the
  // Visibility API under Windows, as ChangeWebContents will briefly hide
  // the WebContents window.
  bool change_tab_contents =
      active_contents_view->web_contents() != new_contents &&
      !tab_change_in_split_view;

  bool will_restore_focus = !browser_->GetTabStripModel()->closing_all() &&
                            GetWidget()->IsVisible() &&
                            !tab_change_in_split_view;
#if BUILDFLAG(IS_MAC)
  // Restoring focus activates the widget, so only restore focus if the widget
  // is already active. When focusing a View doesn't activate the widget, the
  // check is unnecessary.
  // TODO(crbug.com/40486728): Remove once kMacActivateWidgetOnFocusRequest is
  // removed.
  if (base::FeatureList::IsEnabled(
          views::features::kMacActivateWidgetOnFocusRequest)) {
    will_restore_focus &= GetWidget()->IsActive();
  }
#else
  will_restore_focus &= GetWidget()->IsActive();
#endif
  // Update various elements that are interested in knowing the current
  // WebContents.

  // When we toggle the NTP floating bookmarks bar and/or the info bar,
  // we don't want any WebContents to be attached, so that we
  // avoid an unnecessary resize and re-layout of a WebContents.
  if (change_tab_contents) {
    if (will_restore_focus) {
      // Manually clear focus before setting focus behavior so that the focus
      // is not temporarily advanced to an arbitrary place in the UI via
      // SetFocusBehavior(FocusBehavior::NEVER), confusing screen readers.
      // The saved focus for new_contents is restored after it is attached.
      // In addition, this ensures that the next RestoreFocus() will be
      // read out to screen readers, even if focus doesn't actually change.
      GetWidget()->GetFocusManager()->ClearFocus();
    }

    multi_contents_view_->GetInactiveContentsView()->SetWebContents(nullptr);
    active_contents_view->SetWebContents(nullptr);
  }

  // Do this before updating InfoBarContainer as the InfoBarContainer may
  // callback to us and trigger layout.
  if (bookmark_bar_view_.get()) {
    bookmark_bar_view_->SetBookmarkBarState(
        bookmark_bar_state(), BookmarkBar::DONT_ANIMATE_STATE_CHANGE);
  }

  infobar_container_->ChangeInfoBarManager(
      infobars::ContentInfoBarManager::FromWebContents(new_contents));

  // When switching tabs within a split, we want to layout to be done
  // asynchronously in order to ensure the input events are triggered at the
  // expected position.
  UpdateUIForContents(new_contents, !tab_change_in_split_view);

  if (!IsFullscreen() || !tab_change_in_split_view) {
    RevealTopContainerIfNeeded();
  }

  if (change_tab_contents) {
    // When the location bar or other UI focus will be restored, first send a
    // transient root focus so that screen readers announce the current page
    // title before the restored UI focus.
    if (will_restore_focus) {
      ChromeWebContentsViewFocusHelper* focus_helper =
          ChromeWebContentsViewFocusHelper::FromWebContents(new_contents);
      if (focus_helper &&
          focus_helper->GetStoredFocus() != active_contents_view) {
        GetWidget()->UpdateAccessibleNameForRootView();
        GetWidget()
            ->GetRootView()
            ->GetViewAccessibility()
            .NotifyTransientFocus();
      }
    }

    multi_contents_view_->ExecuteOnEachVisibleContentsView(
        base::BindRepeating([](ContentsWebView* contents_view) {
          contents_view->GetWebContentsCloseHandler()->ActiveTabChanged();
        }));

    const tabs::TabInterface* active_tab =
        tabs::TabInterface::GetFromContents(new_contents);
    if (active_tab->IsSplit()) {
      ShowSplitView(/*focus_active_view=*/false);
    } else {
      if (multi_contents_view_->IsInSplitView()) {
        HideSplitView();
      }
      multi_contents_view_->GetActiveContentsView()->SetWebContents(
          new_contents);
    }

    tabs::TabInterface* tab =
        tabs::TabInterface::MaybeGetFromContents(new_contents);
    SadTabHelper* sad_tab_helper = tab ? SadTabHelper::From(tab) : nullptr;
    if (sad_tab_helper) {
      sad_tab_helper->ReinstallInWebView();
    }

    // Temporarily disable fast resize to ensure that the new active tab
    // updates its layout.
    const bool original_fast_resize =
        multi_contents_view_->GetActiveContentsView()->GetFastResize();
    UpdateFastResizeForContentViews(false);
    multi_contents_view_->DeprecatedLayoutImmediately();
    UpdateFastResizeForContentViews(original_fast_resize);
  } else if (tab_change_in_split_view) {
    UpdateActiveTabInSplitView();
  }

  MaybeUpdateStoredFocusForWebContents(new_contents);

  if (will_restore_focus) {
    // We only restore focus if our window is visible, to avoid invoking blur
    // handlers when we are eventually shown.
    new_contents->RestoreFocus();
  } else if (!GetWidget()->IsActive()) {
    // When the window is inactive during tab switch, restore focus for the
    // active web content on activation.
    GetFocusManager()->SetStoredFocusView(nullptr);
    restore_focus_on_activation_ = true;
  }

  // Update all the UI bits.
  UpdateTitleBar();

  CHECK_DEREF(TranslateBubbleController::From(browser_.get())).CloseBubble();
}

void BrowserView::OnTabDetached(content::WebContents* contents,
                                bool was_active) {
  CHECK(contents, base::NotFatalUntil::M162);
  if (!was_active) {
    return;
  }

  // This is to unsubscribe the Window Management permission subscriber.
  window_management_subscription_.reset();

  // We need to reset the current tab contents to null before it gets
  // freed. This is because the focus manager performs some operations
  // on the selected WebContents when it is removed.
  multi_contents_view_->ExecuteOnEachVisibleContentsView(
      base::BindRepeating([](ContentsWebView* contents_view) {
        contents_view->GetWebContentsCloseHandler()->ActiveTabChanged();
      }));

  GetActiveContentsWebView()->SetWebContents(nullptr);
  infobar_container_->ChangeInfoBarManager(nullptr);
}

void BrowserView::ZoomChangedForActiveTab(bool can_show_bubble) {
  auto* app_menu_control = toolbar_button_provider()->GetAppMenuControl();
  bool app_menu_showing = app_menu_control && app_menu_control->IsMenuShowing();
  toolbar_button_provider()->ZoomChangedForActiveTab(can_show_bubble &&
                                                     !app_menu_showing);
}

gfx::Rect BrowserView::GetRestoredBounds() const {
  gfx::Rect bounds;
  ui::mojom::WindowShowState state = ui::mojom::WindowShowState::kDefault;
  browser_widget_->GetWindowPlacement(&bounds, &state);
  return bounds;
}

ui::mojom::WindowShowState BrowserView::GetRestoredState() const {
  gfx::Rect bounds;
  ui::mojom::WindowShowState state = ui::mojom::WindowShowState::kDefault;
  browser_widget_->GetWindowPlacement(&bounds, &state);
  return state;
}

gfx::Rect BrowserView::GetBounds() const {
  return browser_widget_->GetWindowBoundsInScreen();
}

gfx::Size BrowserView::GetContentsSize() const {
  CHECK(initialized_, base::NotFatalUntil::M162);
  return multi_contents_view_->GetActiveContentsContainerView()->size();
}

void BrowserView::SetContentsSize(const gfx::Size& size) {
  CHECK(!GetContentsSize().IsEmpty(), base::NotFatalUntil::M162);

  int width_diff = size.width() - GetContentsSize().width();
  int height_diff = size.height() - GetContentsSize().height();

  // Resizing the window may be expensive, so only do it if the size is wrong.
  if (width_diff == 0 && height_diff == 0) {
    return;
  }

  // If in split view, the size diff needs to be scaled by the split ratio to
  // account for the combined width of both contents views.
  if (multi_contents_view_->IsInSplitView()) {
    const double split_ratio = multi_contents_view_->GetSplitRatio();
    CHECK(split_ratio > 0.0 && split_ratio < 1.0);
    const double divider = multi_contents_view_->GetActiveIndex() == 0
                               ? split_ratio
                               : (1.0 - split_ratio);
    if (multi_contents_view_->GetSplitLayout() ==
        split_tabs::SplitTabLayout::kSideBySide) {
      width_diff = std::round(width_diff / divider);
    } else {
      height_diff = std::round(height_diff / divider);
    }
  }

  gfx::Rect bounds = GetBounds();
  bounds.set_width(bounds.width() + width_diff);
  bounds.set_height(bounds.height() + height_diff);

  // Constrain the final bounds to the current screen's available area. Bounds
  // enforcement applied earlier does not know the specific frame dimensions.
  // Changes to the window size should not generally trigger screen changes.
  auto display =
      display::Screen::Get()->GetDisplayNearestWindow(GetNativeWindow());
  bounds.AdjustToFit(display.work_area());
  SetBounds(bounds);
}

bool BrowserView::IsMaximized() const {
  return browser_widget_->IsMaximized();
}

bool BrowserView::IsMinimized() const {
  return browser_widget_->IsMinimized();
}

void BrowserView::Maximize() {
  browser_widget_->Maximize();
}

void BrowserView::Minimize() {
  browser_widget_->Minimize();
}

void BrowserView::Restore() {
  browser_widget_->Restore();
}

bool BrowserView::IsFullscreen() const {
  return browser_widget_->IsFullscreen();
}

void BrowserView::RestoreFocus() {
  WebContents* selected_web_contents = GetActiveWebContents();
  if (selected_web_contents) {
    selected_web_contents->RestoreFocus();
  }
}

void BrowserView::FullscreenStateChanging() {
  // Skip view changes during close, especially to avoid making new OS requests.
  if (browser_widget_->IsClosed()) {
    return;
  }

  if (base::FeatureList::IsEnabled(features::kAsyncFullscreenWindowState)) {
    PrepareFullscreen(IsFullscreen());
  } else {
    ProcessFullscreen(IsFullscreen(), display::kInvalidDisplayId);
  }
}

void BrowserView::FullscreenStateChanged() {
#if BUILDFLAG(IS_CHROMEOS)
  const auto* frame_view =
      views::AsViewClass<BrowserFrameViewChromeOS>(GetFrameView());
  ImmersiveModeController::From(browser())->SetEnabled(
      frame_view->ShouldEnableImmersiveModeController());
#endif

#if !BUILDFLAG(IS_MAC)
  if (AppUsesWindowControlsOverlay()) {
    // Defer the refresh: the fullscreen transition resizes the HWND
    // synchronously, and updating layer state mid-paint trips
    // cc::Layer::IsPropertyChangeAllowed().
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(
            &BrowserView::RefreshWindowControlsOverlayAfterFullscreenTransition,
            GetAsWeakPtr()));
  }
#endif

#if BUILDFLAG(IS_MAC)
  if (AppUsesWindowControlsOverlay()) {
    UpdateWindowControlsOverlayEnabled();
  }

  // In mac fullscreen the toolbar view is hosted in the overlay widget that has
  // a higher z-order level. This overlay widget should be used for anchoring
  // secondary UIs, otherwise they will be covered by the toolbar.
  views::Widget* widget_for_anchoring =
      WindowFeatureController::From(browser())->UsesImmersiveFullscreenMode() &&
              IsFullscreen()
          ? overlay_widget_.get()
          : nullptr;

  multi_contents_view_->SetProperty(views::kWidgetForAnchoringKey,
                                    widget_for_anchoring);
  GetFrameView()->OnFullscreenStateChanged();

  // Reopen a popup that `OmniboxPopupView::OnFullscreenTransitionStarting()`
  // closed for the transition. This runs after entering and after exiting, as
  // immersive fullscreen keeps the location bar drawn. Skip it in content
  // fullscreen, where the toolbar is hidden. `ReshowPopup()` only reopens the
  // popup for an unfocused draft.
  if (!fullscreen_utils::IsInContentFullscreen(browser())) {
    if (LocationBar* const location_bar = GetLocationBar()) {
      if (OmniboxPopupView* const popup_view =
              location_bar->GetOmniboxPopupView()) {
        popup_view->ReshowPopup();
      }
    }
  }

#endif  // BUILDFLAG(IS_MAC)

  ExclusiveAccessManager::From(browser_)
      ->fullscreen_controller()
      ->WindowFullscreenStateChanged();

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  UpdateNotifiersLayout();
#endif

  if (base::FeatureList::IsEnabled(features::kAsyncFullscreenWindowState)) {
    ToolbarSizeChanged(false);
    GetFrameView()->OnFullscreenStateChanged();

    // Reshow the split view after completing the toolbar sizing.
    const tabs::TabInterface* active_tab =
        browser_->GetTabStripModel()->GetActiveTab();
    if (!IsFullscreen() && active_tab && active_tab->IsSplit()) {
      ShowSplitView(GetActiveContentsWebView()->HasFocus() ||
                    !GetFocusManager()->GetFocusedView());
    }
  }
}

ToolbarButtonProvider* BrowserView::toolbar_button_provider() {
  return ToolbarButtonProvider::From(browser_);
}

autofill::AutofillBubbleHandler* BrowserView::GetAutofillBubbleHandler() {
  return autofill_bubble_handler_.get();
}

LocationBar* BrowserView::GetLocationBar() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (toolbar_ && browser_) {
    if (auto* composer_location =
            magican::composer::GetGoLocationBar(*browser_)) {
      return composer_location;
    }
  }
#endif
  return toolbar_ ? toolbar_->location_bar() : nullptr;
}

ui::AcceleratorProvider* BrowserView::GetAcceleratorProvider() {
  return this;
}

PinnedToolbarActions* BrowserView::GetPinnedToolbarActions() {
  if (browser_->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL) {
    return nullptr;
  }
  // The provider is registered by the toolbar, so it is absent for windows
  // that have no toolbar and during window teardown.
  ToolbarButtonProvider* const provider = toolbar_button_provider();
  return provider ? provider->GetPinnedToolbarActions() : nullptr;
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
views::WebView* BrowserView::composer_bar_for_testing() const {
  return composer_bar_;
}

bool BrowserView::FocusComposerCommand() {
  return composer_bar_ &&
         composer_bar_->SendFocus(magican::mojom::ComposerFocusReason::kCommand);
}

base::RepeatingCallback<bool()> BrowserView::PinComposerAskAuthority() {
  return magican::composer::PinFloorAskAuthority(*browser_);
}

void BrowserView::OfferCapturedComposerAsk(
    content::WebContents& source,
    uint64_t capture_request,
    const std::string& draft_prompt,
    base::OnceCallback<void(bool)> reply) {
  magican::composer::OfferCapturedAsk(*browser_, source, capture_request,
                                     draft_prompt, std::move(reply));
}

bool BrowserView::FocusComposerBarEntry() {
  // The Go location entry delegates to the bar's own focus path (the same
  // SendFocus plumbing the window's focus commands use). A hidden bar
  // declines, so the caller keeps the existing location fallback.
  return composer_bar_ && composer_bar_->SendFocus(
      magican::mojom::ComposerFocusReason::kAddress);
}

void BrowserView::FocusComposerForNewTab(content::WebContents& contents) {
  if (composer_bar_ && composer_bar_->GetVisible() &&
      GetActiveWebContents() == &contents &&
      contents.FocusLocationBarByDefault()) {
    SetFocusToLocationBar(/*is_user_initiated=*/true);
  }
}

void BrowserView::OpenEverydayMagicEar() {
  if (auto* coordinator = MagicanSidePanelCoordinator::From(browser_)) {
    coordinator->ShowEverydayMagicEar();
  }
}

bool BrowserView::StartListeningToActiveTab() {
  if (!GetWidget() || !GetWidget()->IsActive()) {
    return false;
  }
  auto* helper = ActiveNotifiersEar();
  auto* contents = GetActiveWebContents();
  if (!helper || !contents || !helper->CanStartTabAudioCapture()) {
    return false;
  }
  const std::string origin =
      url::Origin::Create(contents->GetLastCommittedURL()).Serialize();
  if (tab_audio_disclosed_origins_.contains(origin)) {
    ClearPendingTabAudioDisclosure();
    return helper->StartTabAudioCapture();
  }
  // First use on this site in this window session: disclose in the native
  // capture strip bound to this exact WebContents and document. The generic
  // notifier entry never starts a first capture by itself.
  ++pending_tab_audio_generation_;
  pending_tab_audio_origin_ = origin;
  pending_tab_audio_contents_ = contents;
  pending_tab_audio_document_ =
      contents->GetPrimaryMainFrame()->GetWeakDocumentPtr();
  pending_tab_audio_navigation_id_ =
      contents->GetPrimaryMainFrame()->GetNavigationId();
  ShowPendingTabAudioDisclosure();
  return true;
}

void BrowserView::ShowPendingTabAudioDisclosure() {
  if (!toolbar_) {
    return;
  }
  toolbar_->SetWheelCaptureDisclosure(
      u"Listen to this tab?",
      u"This tab's audio only. Notes go to the conversation, then to Notes",
      base::BindRepeating(&BrowserView::ConfirmPendingTabAudioDisclosure,
                          weak_ptr_factory_.GetWeakPtr(),
                          pending_tab_audio_generation_),
      base::BindRepeating(&BrowserView::CancelPendingTabAudioDisclosure,
                          weak_ptr_factory_.GetWeakPtr(),
                          pending_tab_audio_generation_));
}

void BrowserView::ConfirmPendingTabAudioDisclosure(uint64_t generation) {
  if (generation != pending_tab_audio_generation_) {
    return;
  }
  auto* helper = ActiveNotifiersEar();
  auto* contents = GetActiveWebContents();
  const bool matches =
      GetWidget() && GetWidget()->IsActive() && pending_tab_audio_origin_ &&
      contents && helper &&
      contents == pending_tab_audio_contents_ &&
      pending_tab_audio_document_.AsRenderFrameHostIfValid() ==
          contents->GetPrimaryMainFrame() &&
      contents->GetPrimaryMainFrame()->GetNavigationId() ==
          pending_tab_audio_navigation_id_ &&
      helper->CanStartTabAudioCapture();
  if (!matches) {
    CancelPendingTabAudioDisclosure(generation);
    return;
  }
  const std::string confirmed = *pending_tab_audio_origin_;
  ClearPendingTabAudioDisclosure();
  tab_audio_disclosed_origins_.insert(confirmed);
  helper->StartTabAudioCapture();
  UpdateNotifiersCapture();
}

void BrowserView::CancelPendingTabAudioDisclosure(uint64_t generation) {
  if (generation != pending_tab_audio_generation_) {
    return;
  }
  ClearPendingTabAudioDisclosure();
  UpdateNotifiersCapture();
}

void BrowserView::ClearPendingTabAudioDisclosure() {
  ++pending_tab_audio_generation_;
  pending_tab_audio_origin_.reset();
  pending_tab_audio_contents_ = nullptr;
  pending_tab_audio_document_ = {};
  pending_tab_audio_navigation_id_ = 0;
  if (toolbar_) {
    toolbar_->SetWheelCaptureControls(false, {}, {});
  }
}

bool BrowserView::OpenEarNotifier() {
  // The Ear drop-down is mounted only while Ear listens or is paused on the
  // active tab; otherwise the caller opens the full-page Ear fallback.
  return HasNotifiersOverlay() && notifiers_->GetGeometry() &&
         (notifiers_->GetGeometry()->ear_listening ||
          notifiers_->GetGeometry()->capture_state ==
              magican::mojom::NotifiersCaptureState::kPaused) &&
         notifiers_->SendCommand(magican::mojom::NotifiersCommand::kOpenEar);
}

bool BrowserView::OpenRunsNotifier() {
  // Dispatch the Runs surface specifically, never the most urgent pill. While
  // startup withholds publishers or the overlay is hidden (cold start), the
  // caller opens the full-page Runs tab instead.
  return CanOpenRunsNotifier() && notifiers_->IsDrawn() &&
         notifiers_->SendCommand(magican::mojom::NotifiersCommand::kOpenRuns);
}

void BrowserView::OnComposerDocumentReady(bool ready) {
  composer_ready_ = ready;
#if BUILDFLAG(IS_MAC)
  if (ready && notifiers_) {
    // Ask for a fresh cue for this floor document, even if the page is the same.
    notifiers_->InvalidatePage();
  }
#endif
  UpdateComposerVisibility();
  InvalidateLayout();
}

void BrowserView::UpdateComposerVisibility() {
  if (!composer_bar_) {
    return;
  }
  const bool visible =
      composer_ready_ && !IsFullscreen() && toolbar_->CanUseComposer();
  if (composer_bar_->GetVisible() != visible) {
    composer_bar_->SetVisible(visible);
    composer_floor_slot_->SetVisible(visible);
    toolbar_->SetComposerActive(visible);
    UpdateComposerTopRow();
  }
}

void BrowserView::UpdateComposerTopRow() {
  if (!composer_bar_ || !toolbar_ || !toolbar_->CanUseComposer()) {
    return;
  }
  auto* location = toolbar_->location_bar_view();
  const bool floor =
      composer_bar_->GetVisible() &&
      !GetProfile()->GetPrefs()->GetBoolean(prefs::kMagicanComposerAtTop);
  const bool identity = floor && composer_bar_->shows_identity_above();
  toolbar_->SetComposerLinkNavigation(identity);
  const bool glance =
      floor && composer_bar_->is_go() && composer_bar_->can_glance();
  // Go keeps Glance, or an empty top row when this page cannot be shared.
  // The page title is a design-page comparison, not the resting row.
  const bool title = false;
  if (composer_identity_at_top_ != identity) {
    CancelComposerAddressTravel();
    if (floor &&
        composer_bar_->motion() != magican::mojom::ComposerMotion::kStill &&
        gfx::Animation::ShouldRenderRichAnimation()) {
      if (identity && !composer_bar_->address_anchor().IsEmpty()) {
        composer_address_start_ =
            composer_bar_->address_anchor() +
            composer_bar_->GetBoundsInScreen().OffsetFromOrigin();
      } else if (composer_bar_->is_go()) {
        composer_address_start_ = location->ComposerTopRowHostBounds();
      }
    }
    composer_identity_at_top_ = identity;
  }
  if (!floor) {
    CancelComposerAddressTravel();
  }
  if (composer_glance_visible_ != glance ||
      composer_page_title_visible_ != title ||
      identity != (location->composer_identity_button() &&
                   location->composer_identity_button()->GetVisible())) {
    composer_glance_visible_ = glance;
    composer_page_title_visible_ = title;
    location->SetComposerTopRow(
        identity, glance, title,
        base::BindRepeating(&BrowserView::SetFocusToLocationBar,
                            weak_ptr_factory_.GetWeakPtr(), true),
        base::BindRepeating(&BrowserView::ActivateComposerGlance,
                            weak_ptr_factory_.GetWeakPtr()));
    location->InvalidateLayout();
  }
  UpdateComposerAddressTravelDestination();
  if (!composer_address_start_.IsEmpty()) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&BrowserView::StartComposerAddressTravel,
                                  weak_ptr_factory_.GetWeakPtr()));
  }
}

void BrowserView::StartComposerAddressTravel() {
  if (composer_address_start_.IsEmpty() || !composer_bar_->IsDrawn() ||
      !toolbar_->IsDrawn()) {
    return;
  }
  const gfx::Rect end = CurrentComposerHostBounds();
  if (end.IsEmpty()) {
    return;
  }
  const auto start = std::exchange(composer_address_start_, gfx::Rect());
  if (start == end ||
      composer_bar_->motion() == magican::mojom::ComposerMotion::kStill ||
      !gfx::Animation::ShouldRenderRichAnimation()) {
    return;
  }
  if (!composer_address_copy_) {
    composer_address_copy_ = AddChildView(std::make_unique<views::Label>());
    composer_address_copy_->SetCanProcessEventsWithinSubtree(false);
    composer_address_copy_->GetViewAccessibility().SetIsIgnored(true);
    composer_address_copy_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    composer_address_copy_->SetPaintToLayer();
    composer_address_copy_->layer()->SetFillsBoundsOpaquely(false);
    // Text on a transparent layer cannot use subpixel antialiasing.
    composer_address_copy_->SetSubpixelRenderingEnabled(false);
    composer_address_copy_->SetEnabledColor(kColorOmniboxText);
    const gfx::FontList font = composer_address_copy_->font_list();
    composer_address_copy_->SetFontList(font.Derive(
        magican::kLinkViewHostFontSize - font.GetFontSize(), gfx::Font::NORMAL,
        gfx::Font::Weight::BOLD));
  }
  const auto host = toolbar_->location_bar_view()->ComposerTopRowHost();
  if (host.empty()) {
    return;
  }
  composer_address_copy_->SetText(host);
  SetComposerAddressTravelBounds(end);
  const float dx = start.x() - end.x();
  const float dy = start.y() - end.y();
  gfx::Transform offset;
  offset.Translate(dx, dy);
  composer_address_copy_->SetTransform(offset);
  composer_address_copy_->layer()->SetOpacity(1.f);
  composer_address_copy_->SetVisible(true);
  const int revision = ++composer_address_travel_revision_;
  const bool calm =
      composer_bar_->motion() == magican::mojom::ComposerMotion::kCalm;
  const auto half = base::Milliseconds(calm ? 110 : 260);
  gfx::Transform midpoint;
  midpoint.Translate(dx / 2.f,
                     dy / 2.f + (composer_identity_at_top_ ? -10.f : 10.f));
  midpoint.Scale(1.04f, 1.04f);
  gfx::Transform landed;
  const float landing_scale = composer_identity_at_top_ ? .87f : 1.f;
  landed.Scale(landing_scale, landing_scale);
  views::AnimationBuilder()
      .OnEnded(base::BindOnce(
          [](base::WeakPtr<BrowserView> view, int revision) {
            if (view && view->composer_address_travel_revision_ == revision) {
              view->CancelComposerAddressTravel();
            }
          },
          weak_ptr_factory_.GetWeakPtr(), revision))
      .Once()
      .SetDuration(half)
      .SetTransform(composer_address_copy_, midpoint, gfx::Tween::LINEAR)
      .Then()
      .SetDuration(half)
      .SetTransform(composer_address_copy_, landed, gfx::Tween::EASE_OUT)
      .SetOpacity(composer_address_copy_, .2f, gfx::Tween::EASE_OUT);
}

gfx::Rect BrowserView::CurrentComposerHostBounds() const {
  if (composer_identity_at_top_) {
    return toolbar_->location_bar_view()->ComposerTopRowHostBounds();
  }
  const auto& anchor = composer_bar_->address_anchor();
  return anchor.IsEmpty()
             ? gfx::Rect()
             : anchor + composer_bar_->GetBoundsInScreen().OffsetFromOrigin();
}

void BrowserView::UpdateComposerAddressTravelDestination() {
  if (composer_address_destination_.IsEmpty()) {
    return;
  }
  const gfx::Rect current = CurrentComposerHostBounds();
  if (current.IsEmpty() ||
      composer_bar_->motion() == magican::mojom::ComposerMotion::kStill) {
    CancelComposerAddressTravel();
  } else if (current != composer_address_destination_) {
    // The destination moves while the capsule grows. Move the base bounds
    // with it and let the layer's existing animation finish.
    SetComposerAddressTravelBounds(current);
  }
}

void BrowserView::SetComposerAddressTravelBounds(const gfx::Rect& bounds) {
  composer_address_destination_ = bounds;
  gfx::Rect copy_bounds = bounds;
  copy_bounds.set_width(std::max(
      bounds.width(), composer_address_copy_->GetPreferredSize().width()));
  composer_address_copy_->SetBoundsRect(
      views::View::ConvertRectFromScreen(this, copy_bounds));
}

void BrowserView::CancelComposerAddressTravel() {
  composer_address_start_ = gfx::Rect();
  composer_address_destination_ = gfx::Rect();
  ++composer_address_travel_revision_;
  if (composer_address_copy_) {
    composer_address_copy_->layer()->GetAnimator()->AbortAllAnimations();
    composer_address_copy_->SetVisible(false);
    composer_address_copy_->SetTransform(gfx::Transform());
  }
}

void BrowserView::ActivateComposerGlance(uint32_t idea) {
  if (!composer_bar_->is_go() || !composer_bar_->can_glance()) {
    return;
  }

  // The final Glance chip asks about the page without supplying a prompt.
  // Use the browser's capture for that click, without taking any selection.
  constexpr uint32_t kAskAboutPage = 3;
  auto* source = GetActiveWebContents();
  if (idea == kAskAboutPage && source &&
      !source->GetController().GetPendingEntry() &&
      magican::MagicanSidePanelCoordinator::UsesFloorChat() &&
      magican::menus::ThreadAskHandler::TryOpen(
          source, /*selection_frame=*/nullptr, /*require_selection=*/false)) {
    return;
  }
  composer_bar_->SendGlance(idea);
}

bool BrowserView::FocusComposerSplitSide(bool left) {
  auto* model = browser_->GetTabStripModel();
  if (!model->ContainsIndex(model->active_index())) {
    return false;
  }
  const auto split = model->GetSplitForTab(model->active_index());
  if (!split) {
    return false;
  }
  int first = -1;
  int last = -1;
  for (int index = 0; index < model->count(); ++index) {
    if (model->GetSplitForTab(index) == split) {
      first = first == -1 ? index : first;
      last = index;
    }
  }
  const int target = left != base::i18n::IsRTL() ? first : last;
  if (target < 0) {
    return false;
  }
  model->ActivateTabAt(target);
  if (auto* active = model->GetActiveWebContents()) {
    active->Focus();
  }
  return true;
}

void BrowserView::SwitchComposerSplitSide() {
  if (multi_contents_view_->IsInSplitView()) {
    FocusComposerSplitSide((multi_contents_view_->GetActiveIndex() == 1) !=
                           base::i18n::IsRTL());
  }
}

void BrowserView::UpdateComposerSplitPlacement() {
  if (!composer_bar_) {
    return;
  }
  composer_floor_slot_->SetPreferredSize(composer_bar_->GetPreferredSize());
  if (multi_contents_view_) {
    multi_contents_view_->SetPresentSingleSplitPane(
        width() < chrome::features::kMagicanMinimumSplitWidth);
  }
}

void BrowserView::LayoutComposerSplit() {
  if (!composer_bar_ || !composer_bar_->GetVisible()) {
    if (composer_split_switch_) {
      composer_split_switch_->SetVisible(false);
    }
    if (composer_split_motion_) {
      composer_split_motion_->Stop();
    }
    composer_split_side_.reset();
    return;
  }
  gfx::Rect floor = composer_floor_slot_->bounds();
  std::optional<int> split_side;
  const bool split =
      multi_contents_view_ && multi_contents_view_->IsInSplitView();
  const bool narrow = width() < chrome::features::kMagicanMinimumSplitWidth;
  composer_split_switch_->SetVisible(split && narrow);
  if (split) {
    auto* active = GetActiveContentsWebView();
    if (active) {
      const gfx::Rect pane =
          views::View::ConvertRectFromScreen(this, active->GetBoundsInScreen());
      if (narrow) {
        const auto size = composer_split_switch_->GetPreferredSize();
        composer_split_switch_->SetBoundsRect(gfx::Rect(
            gfx::Point(pane.right() - size.width() - 12, pane.y() + 8), size));
      } else if (multi_contents_view_->GetSplitLayout() ==
                 split_tabs::SplitTabLayout::kSideBySide) {
        floor.set_x(pane.x());
        floor.set_width(pane.width());
        split_side = multi_contents_view_->GetActiveIndex();
      }
    }
  }
  const bool animate =
      composer_bar_->motion() != magican::mojom::ComposerMotion::kStill &&
      !gfx::Animation::PrefersReducedMotion();
  if ((!split_side || !animate) && composer_split_motion_) {
    composer_split_motion_->Stop();
  }
  if (animate && split_side && composer_split_side_ &&
      split_side != composer_split_side_ &&
      !composer_bar_->bounds().IsEmpty()) {
    composer_split_source_ = composer_bar_->bounds();
    if (!composer_split_motion_) {
      composer_split_motion_ = std::make_unique<ComposerSplitMotion>(*this);
    }
    composer_split_motion_->Start(composer_bar_->motion() ==
                                          magican::mojom::ComposerMotion::kCalm
                                      ? magican::motion::v2::kComposerCalm
                                      : magican::motion::v2::kComposerFull);
  }
  composer_split_side_ = split_side;
  composer_split_destination_ = floor;
  PlaceComposerInFocusedPane();
}

void BrowserView::PlaceComposerInFocusedPane() {
  const auto* motion = composer_split_motion_.get();
  gfx::Rect bounds = composer_split_destination_;
  if (motion && motion->is_animating()) {
    bounds = gfx::Tween::RectValueBetween(
        magican::motion::v2::EaseSettle(motion->progress()),
        composer_split_source_, bounds);
  }
  composer_bar_->SetBoundsRect(bounds);
  // The Link view follows the Composer, including while it slides between
  // split panes.
  UpdateComposerPageAxis();
}

void BrowserView::UpdateComposerPageAxis() {
  auto* location = toolbar_ ? toolbar_->location_bar_view() : nullptr;
  if (!location) {
    return;
  }
  std::optional<int> axis;
  if (composer_bar_ && composer_bar_->GetVisible() &&
      !composer_bar_->bounds().IsEmpty()) {
    axis = composer_bar_->GetBoundsInScreen().CenterPoint().x();
  }
  location->SetComposerPageAxis(axis);
}

void BrowserView::UpdateComposerDock() {
  if (auto* layout = GetBrowserViewLayout()) {
    layout->set_composer_at_top(
        GetProfile()->GetPrefs()->GetBoolean(prefs::kMagicanComposerAtTop));
    UpdateComposerTopRow();
    InvalidateLayout();
  }
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
magican::em::EmTabHelper* BrowserView::ActiveNotifiersEar() const {
  if (!notifiers_) {
    return nullptr;
  }
  auto* active = browser_->GetTabStripModel()->GetActiveTab();
  auto* features = active ? active->GetTabFeatures() : nullptr;
  return features ? features->magican_em_tab_helper() : nullptr;
}

magican::em::EmTabHelper* BrowserView::BackgroundNotifiersEar() const {
  if (!notifiers_) {
    return nullptr;
  }
  auto* model = browser_->GetTabStripModel();
  auto* active = model->GetActiveTab();
  for (int i = 0; i < model->GetTabCount(); ++i) {
    auto* tab = model->GetTabAtIndex(i);
    if (!tab || tab == active) {
      continue;
    }
    auto* features = tab->GetTabFeatures();
    auto* helper = features ? features->magican_em_tab_helper() : nullptr;
    if (helper && helper->capture_service() &&
        helper->CanControlBackgroundTabAudio()) {
      return helper;
    }
  }
  return nullptr;
}

void BrowserView::WatchNotifiersCapture() {
  notifiers_capture_subscriptions_.clear();
  notifiers_ear_unread_subscription_ = {};
  auto* active = ActiveNotifiersEar();
  auto* background = BackgroundNotifiersEar();
  if (background) {
    watched_background_ear_ = background->GetWeakPtr();
  } else {
    watched_background_ear_.reset();
  }
  if (!notifiers_) {
    return;
  }
  if (active && active->capture_service()) {
    notifiers_ear_unread_subscription_ =
        active->capture_service()->AddListener(base::BindRepeating(
            &BrowserView::UpdateNotifiersCapture,
            weak_ptr_factory_.GetWeakPtr()));
  }
  auto watch = [this](magican::em::EmTabHelper* helper) {
    if (helper) {
      notifiers_capture_subscriptions_.push_back(helper->ObserveListening(
          base::BindRepeating(&BrowserView::UpdateNotifiersCapture,
                              weak_ptr_factory_.GetWeakPtr())));
    }
  };
  watch(active);
  if (background != active) {
    watch(background);
  }
  UpdateNotifiersCapture();
}

void BrowserView::UpdateNotifiersCapture() {
  magican::composer::RevalidateNativeMeetingQuickChat(*browser_);
  if (!notifiers_) {
    return;
  }
  if (watched_background_ear_ != BackgroundNotifiersEar()) {
    WatchNotifiersCapture();
    return;
  }
  auto* helper = ActiveNotifiersEar();
  auto* owner = helper ? helper->capture_service() : nullptr;
  notifiers_->SetEarUnread(owner ? owner->EarUnread() : 0);
  notifiers_->SetEarArrivalRevision(owner ? owner->EarArrivalRevision() : 0);
  notifiers_->SetEarAvailable(helper && helper->CanStartTabAudioCapture());
  if (pending_tab_audio_origin_) {
    auto* contents = GetActiveWebContents();
    if (!contents || !helper || contents != pending_tab_audio_contents_ ||
        pending_tab_audio_document_.AsRenderFrameHostIfValid() !=
            contents->GetPrimaryMainFrame() ||
        contents->GetPrimaryMainFrame()->GetNavigationId() !=
            pending_tab_audio_navigation_id_) {
      ClearPendingTabAudioDisclosure();
    } else if (toolbar_) {
      ShowPendingTabAudioDisclosure();
      return;
    }
  }
  auto* service = helper && helper->IsListening() ? owner : nullptr;
  using Dial = magican::mojom::NotifiersEarLoudness;
  using Capture = magican::mojom::NotifiersCaptureState;
  using TabCaptureSnapshot = magican::em::TabCaptureSnapshot;
  using TabCaptureState = magican::em::TabCaptureState;
  using TabAudioControl = magican::em::TabAudioControl;
  auto capture = helper ? helper->CaptureSnapshot(/*active_tab=*/true)
                        : TabCaptureSnapshot{};
  bool background_capture = false;
  // Passive foreground observation must not hide a live background recorder.
  if (!capture.has_audio()) {
    if (auto* background = BackgroundNotifiersEar()) {
      helper = background;
      capture = helper->CaptureSnapshot(/*active_tab=*/false);
      background_capture = true;
    }
  }
  std::u16string capture_status;
  std::u16string capture_scope;
  switch (capture.state) {
    case TabCaptureState::kStopped:
      notifiers_->SetEarCaptureState(Capture::kStopped);
      break;
    case TabCaptureState::kRecording:
    case TabCaptureState::kOwnTab:
    case TabCaptureState::kPaused: {
      const bool paused = capture.state == TabCaptureState::kPaused;
      notifiers_->SetEarCaptureState(
          paused ? Capture::kPaused
                 : (background_capture ? Capture::kRecording
                                       : Capture::kOwnTab));
      capture_status = paused ? u"Listening paused" : u"Listening";
      if (auto* contents = helper ? helper->web_contents() : nullptr) {
        std::u16string title = gfx::TruncateString(
            base::CollapseWhitespace(contents->GetTitle(), false), 60,
            gfx::CHARACTER_BREAK);
        if (!title.empty()) {
          base::i18n::SanitizeUserSuppliedString(&title);
          capture_status += u" · " + title;
        }
      }
      capture_scope = background_capture
                          ? magican::em::BackgroundTabCaptureScopeLabel(paused)
                          : magican::em::TabCaptureScopeLabel(
                                capture.state, capture.has_audio());
      if (capture.has_audio()) {
        capture_scope += u" · notes go to the conversation, then to Notes";
      }
      break;
    }
  }
  if (toolbar_) {
    base::RepeatingClosure toggle;
    base::RepeatingClosure stop;
    base::RepeatingClosure open_notes;
    auto* contents = helper ? helper->web_contents() : nullptr;
    auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
    const bool paused = capture.state == TabCaptureState::kPaused;
    if (frame && !capture_status.empty()) {
      auto act = [](base::WeakPtr<BrowserView> view,
                    content::WeakDocumentPtr document, int64_t navigation_id,
                    TabCaptureSnapshot expected, TabAudioControl action) {
        if (!view || !view->GetWidget() || !view->GetWidget()->IsActive()) {
          return;
        }
        auto* source = document.AsRenderFrameHostIfValid();
        auto* source_contents =
            source ? content::WebContents::FromRenderFrameHost(source)
                   : nullptr;
        if (!source_contents ||
            source_contents->GetPrimaryMainFrame() != source ||
            source->GetNavigationId() != navigation_id ||
            (action != TabAudioControl::kStop &&
             source_contents->GetController().GetPendingEntry())) {
          return;
        }
        auto* tab = tabs::TabInterface::MaybeGetFromContents(source_contents);
        if (!tab || tab->GetBrowserWindowInterface() != view->browser_) {
          return;
        }
        auto* features = tab->GetTabFeatures();
        auto* current_helper =
            features ? features->magican_em_tab_helper() : nullptr;
        const bool is_active =
            tab == view->browser_->GetTabStripModel()->GetActiveTab();
        if (!current_helper ||
            current_helper->CaptureSnapshot(is_active) != expected) {
          return;
        }
        if (expected.has_audio()) {
          current_helper->ControlTabAudio(action, document,
                                          expected.audio_session);
          return;
        }

        if (!is_active) {
          return;
        }
        switch (action) {
          case TabAudioControl::kPause:
            current_helper->PauseListening();
            break;
          case TabAudioControl::kResume:
            current_helper->ResumeListening();
            break;
          case TabAudioControl::kStop:
            current_helper->StopListening();
            break;
        }
      };
      toggle = base::BindRepeating(
          act, weak_ptr_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
          frame->GetNavigationId(), capture,
          paused ? TabAudioControl::kResume : TabAudioControl::kPause);
      stop = base::BindRepeating(
          act, weak_ptr_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
          frame->GetNavigationId(), capture, TabAudioControl::kStop);
    }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    if (frame && !background_capture && !capture_status.empty() && helper &&
        chrome::PackagedMagicanFloorOwnsChat(chrome::GetMagicanUiOrigin())) {
      if (auto meeting = helper->ActiveTabAudioMeeting()) {
        auto current = base::BindRepeating(
            [](base::WeakPtr<BrowserView> view,
               content::WeakDocumentPtr document, int64_t navigation_id,
               const std::pair<std::string, std::string>& expected) {
              auto* source = document.AsRenderFrameHostIfValid();
              auto* active = view ? view->GetActiveWebContents() : nullptr;
              auto* owner = view ? view->ActiveNotifiersEar() : nullptr;
              return view && view->GetWidget() &&
                     view->GetWidget()->IsActive() && source && active &&
                     source == active->GetPrimaryMainFrame() &&
                     source->GetNavigationId() == navigation_id &&
                     !active->GetController().GetPendingEntry() && owner &&
                     owner->ActiveTabAudioMeeting() == expected;
            },
            weak_ptr_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
            frame->GetNavigationId(), *meeting);
        open_notes = base::BindRepeating(
            [](base::WeakPtr<BrowserView> view,
               content::WeakDocumentPtr document, std::string thread,
               base::RepeatingCallback<bool()> current) {
              auto* source = document.AsRenderFrameHostIfValid();
              if (view && source && current.Run()) {
                magican::composer::OpenNativeMeetingQuickChat(
                    *view->browser_, *source, thread, current,
                    base::BindOnce(
                        [](base::WeakPtr<BrowserView> view,
                           base::RepeatingCallback<bool()> current,
                           bool opened) {
                          if (view && view->toolbar_ && current.Run()) {
                            view->toolbar_->SetWheelCaptureNotesResult(opened);
                          }
                        },
                        view, current));
              }
            },
            weak_ptr_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
            meeting->second, std::move(current));
      }
    }
#endif
    toolbar_->SetWheelCaptureControls(paused, std::move(toggle),
                                      std::move(stop), std::move(open_notes));
    toolbar_->SetWheelCaptureStatus(
        std::move(capture_status), std::move(capture_scope),
        capture.has_audio(), capture.audio_recording());
  }
  if (!service) {
    notifiers_->SetEarListening(false);
    return;
  }
  switch (service->selection_loudness()) {
    case magican::em::Loudness::kQuiet:
      notifiers_->SetEarListening(true, Dial::kQuiet);
      break;
    case magican::em::Loudness::kGraded:
      notifiers_->SetEarListening(true, Dial::kGraded);
      break;
    case magican::em::Loudness::kBold:
      notifiers_->SetEarListening(true, Dial::kBold);
      break;
  }
}

#if BUILDFLAG(IS_MAC)
void BrowserView::WheelStripPickScreenRegion() {
  if (!magican::helpers::DesktopScreenActionAvailable(
          magican::helpers::ScreenAction::kRegion)) {
    return;
  }
  auto* contents = GetActiveWebContents();
  auto* frame = contents ? contents->GetPrimaryMainFrame() : nullptr;
  auto authority = magican::startup::LiveWindowScope(*browser_);
  if (!GetWidget() || !GetWidget()->IsActive() || !frame ||
      !frame->IsActive() || !authority ||
      browser_->GetProfile()->IsOffTheRecord() ||
      browser_->GetProfile()->GetPrefs()->GetBoolean(
          prefs::kDisableScreenshots) ||
      contents->GetController().GetPendingEntry()) {
    return;
  }
  magican::helpers::ScreenCaptureScope scope{authority->scope.principal,
                                             authority->scope.workspace};
  auto* helper = ActiveNotifiersEar();
  const auto custody = helper ? helper->CaptureSnapshot(/*active_tab=*/true)
                              : magican::em::TabCaptureSnapshot{};
  auto check = base::BindRepeating(
      [](base::WeakPtr<BrowserView> view,
         const content::WeakDocumentPtr& document, int64_t navigation_id,
         const magican::em::TabCaptureSnapshot& expected,
         const magican::startup::WindowScopeAuthority& authority) {
        return view && view->WheelStripScreenCaptureCustodyCurrent(
                           document, navigation_id, expected, authority);
      },
      weak_ptr_factory_.GetWeakPtr(), frame->GetWeakDocumentPtr(),
      frame->GetNavigationId(), custody, std::move(*authority));
  // The blocking supervisor can only ask the UI to revalidate the action.
  // If the UI is unavailable, fail closed promptly. A late reply owns its
  // result independently and cannot revive the rejected picker.
  magican::helpers::TriggerScopedDesktopRegion(
      std::move(scope),
      base::BindRepeating(
          [](scoped_refptr<base::SequencedTaskRunner> ui_sequence,
             base::RepeatingCallback<bool()> current) {
            if (ui_sequence->RunsTasksInCurrentSequence()) {
              return current.Run();
            }
            struct Reply {
              base::WaitableEvent ready;
              bool current = false;
            };
            auto reply = base::MakeRefCounted<base::RefCountedData<Reply>>();
            if (!ui_sequence->PostTask(
                    FROM_HERE, base::BindOnce(
                                   [](base::RepeatingCallback<bool()> check,
                                      scoped_refptr<base::RefCountedData<Reply>>
                                          result) {
                                     result->data.current = check.Run();
                                     result->data.ready.Signal();
                                   },
                                   std::move(current), reply))) {
              return false;
            }
            return reply->data.ready.TimedWait(base::Milliseconds(250)) &&
                   reply->data.current;
          },
          base::SequencedTaskRunner::GetCurrentDefault(), std::move(check)));
}

bool BrowserView::WheelStripScreenCaptureCustodyCurrent(
    content::WeakDocumentPtr document,
    int64_t navigation_id,
    const magican::em::TabCaptureSnapshot& expected,
    const magican::startup::WindowScopeAuthority& authority) {
  const auto current_authority = magican::startup::LiveWindowScope(*browser_);
  const bool window_active = GetWidget() && GetWidget()->IsActive() &&
                             !browser_->GetProfile()->IsOffTheRecord() &&
                             !browser_->GetProfile()->GetPrefs()->GetBoolean(
                                 prefs::kDisableScreenshots);
  auto* source = document.AsRenderFrameHostIfValid();
  auto* active = GetActiveWebContents();
  auto* source_contents =
      source ? content::WebContents::FromRenderFrameHost(source) : nullptr;
  const bool same_document = source_contents && source->IsActive() &&
                             source_contents->GetPrimaryMainFrame() == source &&
                             active == source_contents;
  const bool pending_entry =
      same_document && source_contents->GetController().GetPendingEntry();
  const int64_t current_navigation = source ? source->GetNavigationId() : 0;
  magican::em::TabCaptureSnapshot current;
  if (same_document) {
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(source_contents);
        tab && tab->GetBrowserWindowInterface() == browser_) {
      if (auto* features = tab->GetTabFeatures()) {
        if (auto* current_helper = features->magican_em_tab_helper()) {
          current = current_helper->CaptureSnapshot(
              tab == browser_->GetTabStripModel()->GetActiveTab());
        }
      }
    }
  }
  return magican::em::CaptureCustodyHolds(
      window_active, same_document, current_navigation, navigation_id,
      pending_entry, current, expected,
      current_authority && *current_authority == authority);
}
#endif

void BrowserView::UpdateNotifiersLayout() {
  if (!notifiers_ || !initialized_) {
    return;
  }
#if BUILDFLAG(IS_MAC)
  if (magican_account_chrome_hidden_) {
    notifiers_->SetPageArea(gfx::Rect(), height(), /*presentation=*/true);
    notifiers_->SetVisible(false);
    return;
  }
#endif
  if (notifiers_capture_subscriptions_.empty()) {
    WatchNotifiersCapture();
  }
  auto* page = GetActiveContentsWebView();
  auto* active_contents = GetActiveWebContents();
  const auto* fullscreen =
      ExclusiveAccessManager::From(browser_)->fullscreen_controller();
  const bool presentation =
      IsFullscreen() || fullscreen->IsWindowFullscreenForTabOrPending() ||
      (active_contents && fullscreen->IsFullscreenWithinTab(active_contents));
  const gfx::Rect area = page ? views::View::ConvertRectToTarget(
                                    page, this, page->GetLocalBounds())
                              : gfx::Rect();
  notifiers_->SetPageArea(area, height(), presentation);
}
#endif

bool BrowserView::CanOpenRunsNotifier() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  return HasNotifiersOverlay() && notifiers_->profile_publishers_allowed();
#else
  return false;
#endif
}

void BrowserView::OpenRunsNotifierItem(const std::string& pending_item_id) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (CanOpenRunsNotifier()) {
    notifiers_->SendCommand(magican::mojom::NotifiersCommand::kOpenRunsItem,
                            /*anchor_x=*/0, pending_item_id);
  }
#endif
}

bool BrowserView::HasNotifiersOverlay() const {
#if BUILDFLAG(IS_MAC)
  return notifiers_ && !magican_account_chrome_hidden_;
#elif BUILDFLAG(IS_LINUX)
  return notifiers_ != nullptr;
#else
  return false;
#endif
}

bool BrowserView::OpenThisPageNotifiers(const gfx::Rect& anchor_in_screen) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (HasNotifiersOverlay() && !anchor_in_screen.IsEmpty()) {
    const gfx::Point anchor = views::View::ConvertPointFromScreen(
        notifiers_, anchor_in_screen.CenterPoint());
    return notifiers_->SendCommand(
        magican::mojom::NotifiersCommand::kOpenThisPage, anchor.x());
  }
#endif
  return false;
}

void BrowserView::ShowComposerPageInfo() {
  if (composer_bar_ && composer_bar_->GetVisible()) {
    if (auto* location = GetLocationBarView()) {
      location->ShowPageInfoDialogFrom(composer_bar_);
    }
  }
}
#endif

void BrowserView::SetFocusToLocationBar(bool is_user_initiated) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (composer_bar_ && composer_bar_->GetVisible()) {
    if (!is_user_initiated) {
      // Startup and tab focus restoration can request the omnibox without
      // a user action. Keep focus in the page while Composer is collapsed.
      if (auto* contents = GetActiveWebContents()) {
        contents->Focus();
      }
      return;
    }
    // A Go presentation owns the location entry: the admitted-bar delegate
    // serves this command directly — the same single route the entry's own
    // focus request uses (ChromeAdapter::OnFocusRequested) — rather than a
    // raw SendFocus here that the entry's delegate would only repeat after
    // this first attempt declined.
    if (magican::composer::GetGoLocationBar(*browser_)) {
      if (magican::composer::FocusGoLocationEntryInComposerBar(*browser_)) {
        return;
      }
      // Declined (bar has no live composer session or the page declined).
      // Falling through would re-send the identical request through the
      // entry's delegate, so keep focus in the page, mirroring the
      // tab-restore branch above. The not-admitted/hidden bar never enters
      // this branch; it keeps the entry fallback below.
      return;
    }
    if (composer_bar_->SendFocus(magican::mojom::ComposerFocusReason::kAddress)) {
      return;
    }
  }
#endif
  // On Windows, changing focus to the location bar causes the browser window to
  // become active. This can steal focus if the user has another window open
  // already. On Chrome OS, changing focus makes a view believe it has a focus
  // even if the widget doens't have a focus. Either cases, we need to ignore
  // this when the browser window isn't active.
#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_CHROMEOS)
  if (!IsActive()) {
    return;
  }
#endif
  if (!IsLocationBarVisible()) {
    return;
  }

  LocationBar* location_bar = GetLocationBar();
  location_bar->FocusLocation(is_user_initiated,
                              /*clear_focus_if_failed=*/true);
}

void BrowserView::UpdateReloadStopState(bool is_loading, bool force) {
  ReloadControl::Mode mode =
      is_loading ? ReloadControl::Mode::kStop : ReloadControl::Mode::kReload;
  ReloadControl* reload_button =
      ToolbarButtonProvider::From(browser_)->GetReloadButton();
  if (reload_button) {
    reload_button->ChangeMode(mode, force);
  }
}

void BrowserView::UpdateToolbar(content::WebContents* contents) {
  // We may end up here during destruction.
  if (toolbar_) {
    toolbar_->Update(contents);
  }
  for (ContentsContainerView* contents_container :
       multi_contents_view_->contents_container_views()) {
    contents_container->mini_toolbar()->UpdateContents();
  }
}

bool BrowserView::UpdateToolbarSecurityState() {
  // We may end up here during destruction.
  if (toolbar_) {
    return toolbar_->UpdateSecurityState();
  }

  return false;
}

void BrowserView::UpdateCustomTabBarVisibility(bool visible, bool animate) {
  if (toolbar_) {
    toolbar_->UpdateCustomTabBarVisibility(visible, animate);
  }
}

void BrowserView::ResetToolbarTabState(content::WebContents* contents) {
  // We may end up here during destruction.
  if (toolbar_) {
    toolbar_->ResetTabState(contents);
  }
}

void BrowserView::FocusToolbar() {
  // Temporarily reveal the top-of-window views (if not already revealed) so
  // that the toolbar is visible and is considered focusable. If the
  // toolbar gains focus, ImmersiveModeController will keep the top-of-window
  // views revealed.
  std::unique_ptr<ImmersiveRevealedLock> focus_reveal_lock =
      ImmersiveModeController::From(browser())->GetRevealedLock(
          ImmersiveModeController::ANIMATE_REVEAL_YES);

  // Start the traversal within the main toolbar. SetPaneFocus stores
  // the current focused view before changing focus.
  ToolbarButtonProvider::From(browser_)->FocusToolbar();
}

void BrowserView::ToolbarSizeChanged(bool is_animating) {
  // No need to re-layout if the browser has already closed. This is unnecessary
  // and dangerous. For tab modal, its modal dialog manager have already gone.
  // Layout will cause CHECK failure due to missing modal dialog manager.
  if (browser()->IsDeleteScheduled()) {
    return;
  }

  if (is_animating) {
    UpdateFastResizeForContentViews(true);
  }
  UpdateUIForContents(GetActiveWebContents());

  // Do nothing if we're currently participating in a tab dragging process. The
  // fast resize bit will be reset and the web contents will get re-layed out
  // after the tab dragging ends.
  if (browser_widget()->tab_drag_kind() != TabDragKind::kNone) {
    return;
  }

  if (is_animating) {
    UpdateFastResizeForContentViews(false);
  }

  // When transitioning from animating to not animating we need to make sure the
  // multi_contents_view_ gets laid out. If we don't do this and the bounds
  // haven't changed multi_contents_view_ won't get a Layout and we'll end up
  // with a gray rect because the clip wasn't updated.
  if (!is_animating) {
    for (auto* contents_web_view : GetAllVisibleContentsWebViews()) {
      contents_web_view->InvalidateLayout();
    }
    multi_contents_view_->DeprecatedLayoutImmediately();
  }

  // Web apps that use Window Controls Overlay (WCO) revert back to the
  // standalone style title bar when infobars are visible. Update the enabled
  // state of WCO when the size of the toolbar changes since this indicates
  // that the visibility of the infobar may have changed.
  if (AppUsesWindowControlsOverlay()) {
    UpdateWindowControlsOverlayEnabled();
  }

  if (AppUsesUnframedMode()) {
    UpdateUnframedModeEnabled();
  }
}

void BrowserView::TabDraggingStatusChanged(bool is_dragging) {
#if !BUILDFLAG(IS_LINUX)
  UpdateFastResizeForContentViews(is_dragging);

  if (!is_dragging) {
    // When tab dragging is ended, we need to make sure the web contents get
    // re-layed out. Otherwise we may see web contents get clipped to the window
    // size that was used during dragging.
    for (auto* contents_web_view : GetAllVisibleContentsWebViews()) {
      contents_web_view->InvalidateLayout();
    }
    multi_contents_view_->DeprecatedLayoutImmediately();
  }
#endif
}

TabDragTarget* BrowserView::GetTabDragTarget(
    const gfx::Point& point_in_screen) {
  if (ShouldDrawVerticalTabStrip()) {
    if (vertical_tab_strip_region_view_) {
      if (auto* target = vertical_tab_strip_region_view_->GetTabDragTarget(
              point_in_screen)) {
        return target;
      }
    }
  } else if (base::FeatureList::IsEnabled(tabs::kTabStripUnification) &&
             horizontal_tab_strip_region_view_) {
    if (auto* target = horizontal_tab_strip_region_view_->GetTabDragTarget(
            point_in_screen)) {
      return target;
    }
  }
  if (multi_contents_view_->IsInSplitView() ||
      !multi_contents_view_->IsDragAndDropEnabled()) {
    return nullptr;
  }
  if (!multi_contents_view_->GetBoundsInScreen().Contains(point_in_screen)) {
    return nullptr;
  }
  return &multi_contents_view_->drop_target_controller();
}

#if BUILDFLAG(IS_CHROMEOS)

void BrowserView::OnLockedForOnTaskUpdated(bool locked_for_on_task) {
  // Use immersive mode for tabbed PWA.
  if (WindowFeatureController::From(browser())->CanSupportWindowFeature(
          WindowFeatureController::WindowFeature::kFeatureTabStrip)) {
    CHECK_NE(
        GetNativeWindow()->GetProperty(chromeos::kUseImmersiveInTrustedPinned),
        locked_for_on_task);
    GetNativeWindow()->SetProperty(chromeos::kUseImmersiveInTrustedPinned,
                                   locked_for_on_task);
  }
  // TODO(crbug.com/429215055): Move this logic to window manager.
  SetCanMinimize(!locked_for_on_task);
  SetShowCloseButton(!locked_for_on_task);
}

bool BrowserView::IsLockedFullscreen() const {
  const auto* frame_view =
      views::AsViewClass<BrowserFrameViewChromeOS>(GetFrameView());
  return frame_view->IsLockedFullscreen();
}

#endif

base::CallbackListSubscription BrowserView::AddOnLinkOpeningFromGestureCallback(
    OnLinkOpeningFromGestureCallback callback) {
  return link_opened_from_gesture_callbacks_.Add(callback);
}

void BrowserView::LinkOpeningFromGesture(WindowOpenDisposition disposition) {
  link_opened_from_gesture_callbacks_.Notify(disposition);
}

bool BrowserView::AppUsesWindowControlsOverlay() const {
  auto* const app_controller = web_app::AppBrowserController::From(browser());
  return app_controller && app_controller->AppUsesWindowControlsOverlay();
}

bool BrowserView::AppUsesTabbed() const {
  auto* const app_controller = web_app::AppBrowserController::From(browser());
  return app_controller && app_controller->AppUsesTabbed();
}

bool BrowserView::IsWindowControlsOverlayEnabled() const {
  return window_controls_overlay_enabled_;
}

void BrowserView::UpdateWindowControlsOverlayEnabled() {
  UpdateWindowControlsOverlayAvailable();

  // Window Controls Overlay (WCO) is enabled when it is available in the window
  // and declared in the app manifest. Additionally, if the
  // `kDesktopPWAsWindowControlsOverlayWithNoToggle` feature flag is disabled,
  // the user must also enable WCO via the toggle; otherwise, no further user
  // action is required. See `UpdateWindowControlsOverlayAvailable()` for the
  // conditions under which WCO is available.
  auto* const app_controller = web_app::AppBrowserController::From(browser());
  bool enabled = is_window_controls_overlay_available_ && app_controller &&
                 app_controller->IsWindowControlsOverlayEnabled();

  if (enabled == window_controls_overlay_enabled_) {
    return;
  }

  window_controls_overlay_enabled_ = enabled;

  // Clear the title-bar-area rect when window controls overlay is disabled.
  if (!window_controls_overlay_enabled_) {
    // The web contents can be null while the window is closing, but possibly
    // also at other times. See https://crbug.com/40924318.
    SafeInvoke(GetActiveWebContents())
        .Then(&content::WebContents::UpdateWindowControlsOverlay, gfx::Rect());
  }

  if (web_app_frame_toolbar()) {
    web_app_frame_toolbar()->OnWindowControlsOverlayEnabledChanged();
  }

  SafeInvoke(browser_widget_.get())
      .Then(&BrowserWidget::GetFrameView)
      .Then(&BrowserFrameView::WindowControlsOverlayEnabledChanged);

  // When Window Controls Overlay is enabled or disabled, the browser window
  // needs to be re-layed out to make sure the title bar and web contents appear
  // in the correct locations.
  InvalidateLayout();

  const std::u16string& state_change_text =
      IsWindowControlsOverlayEnabled()
          ? l10n_util::GetStringUTF16(
                IDS_WEB_APP_WINDOW_CONTROLS_OVERLAY_ENABLED_ALERT)
          : l10n_util::GetStringUTF16(
                IDS_WEB_APP_WINDOW_CONTROLS_OVERLAY_DISABLED_ALERT);
#if BUILDFLAG(IS_MAC)
  if (browser_widget_) {
    browser_widget_->browser_native_widget()->AnnounceTextInInProcessWindow(
        state_change_text);
  }
#else
  GetViewAccessibility().AnnounceText(state_change_text);
#endif
}

void BrowserView::RefreshWindowControlsOverlayAfterFullscreenTransition() {
  UpdateWindowControlsOverlayEnabled();
  // Schedule (don't force) a layout; a synchronous layout here can mutate
  // compositor state while a frame is still being painted.
  InvalidateLayout();
}

void BrowserView::OnWindowDidShow() {
  if (window_has_shown_) {
    return;
  }
  window_has_shown_ = true;

  startup_metric_utils::GetBrowser().RecordBrowserWindowDisplay(
      base::TimeTicks::Now());

  // Nothing to do for non-tabbed windows.
  if (browser_->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL) {
    return;
  }

  // Show any pending global error bubble.
  GlobalErrorService* service =
      GlobalErrorServiceFactory::GetForProfile(browser_->GetProfile());
  GlobalError* error = service->GetFirstGlobalErrorWithBubbleView();
  if (error) {
    error->ShowBubbleView(browser_);
  }
}

void BrowserView::UpdateWindowControlsOverlayAvailable() {
  bool available = AppUsesWindowControlsOverlay();

  // An empty InfoBarContainerView should not disable WCO, even before layout
  // updates visibility.
  if ((toolbar_ && toolbar_->custom_tab_bar() &&
       toolbar_->custom_tab_bar()->GetVisible()) ||
      (infobar_container_ && !infobar_container_->IsEmpty())) {
    available = false;
  }

  if (ImmersiveModeController::From(browser())->IsEnabled()) {
    available = false;
  }

#if BUILDFLAG(IS_MAC)
  // On macOS, when in fullscreen mode, window controls (the menu bar, title
  // bar, and toolbar) are attached to a separate NSView that slides down from
  // the top of the screen, independent of, and overlapping the WebContents.
  // Disable WCO when in fullscreen, because this space is inaccessible to
  // WebContents. https://crbug.com/41431787.
  if (browser_widget_ && IsFullscreen()) {
    available = false;
  }
#endif

  if (available == is_window_controls_overlay_available_) {
    return;
  }

  CHECK(AppUsesWindowControlsOverlay(), base::NotFatalUntil::M162);
  is_window_controls_overlay_available_ = available;

  if (web_app_frame_toolbar()) {
    web_app_frame_toolbar()->SetWindowControlsOverlayToggleVisible(available);
  }
}

void BrowserView::UpdateUnframedModeEnabled() {
  bool unframed_mode_enabled = AppUsesUnframedMode();

  // The final visibility of both the CustomTabBarView and the
  // InfobarContainerView is determined by BrowserView::Layout() - initially
  // they will start as visible by default. However BrowserView::Layout() is
  // also dependent on the state of `unframed_mode_enabled_`. To ensure these
  // visibility checks are performed once both views have reached a valid state
  // we must wait for BrowserView::Layout() to resolve first.
  // TODO(crbug.com/429093006): This circular dependency should be resolved and
  // checks against the existence of the custom tab bar or infobar container
  // should be independent of layout state.
  if (!needs_layout() && toolbar_ && toolbar_->custom_tab_bar() &&
      toolbar_->custom_tab_bar()->GetVisible()) {
    unframed_mode_enabled = false;
  } else if (!needs_layout() && infobar_container_ &&
             infobar_container_->GetVisible()) {
    unframed_mode_enabled = false;
  } else if (ImmersiveModeController::From(browser())->IsEnabled()) {
    unframed_mode_enabled = false;
  }

  if (auto* web_contents = GetActiveWebContents()) {
    // Last committed URL is null when PWA is opened from chrome://apps.
    url::Origin origin = url::Origin::Create(web_contents->GetVisibleURL());
    if (!origin.opaque()) {
      blink::mojom::PermissionStatus status =
          web_contents->GetPrimaryMainFrame()
              ->GetBrowserContext()
              ->GetPermissionController()
              ->GetPermissionResultForOriginWithoutContext(
                  content::PermissionDescriptorUtil::
                      CreatePermissionDescriptorForPermissionType(
                          blink::PermissionType::WINDOW_MANAGEMENT),
                  origin)
              .status;

      window_management_permission_granted_ =
          status == blink::mojom::PermissionStatus::GRANTED;
    }

    auto* const app_controller = web_app::AppBrowserController::From(browser());
    if (unframed_mode_enabled && app_controller &&
        !app_controller->UrlMatchesUnframedPattern(
            web_contents->GetVisibleURL())) {
      unframed_mode_enabled = false;
    }
  } else {
    // Defaults to the value of `unframed_mode_enabled` if web contents are
    // null. These get overridden when the app is launched and its web contents
    // are ready.
    window_management_permission_granted_ = unframed_mode_enabled;
  }

  if (unframed_mode_enabled == unframed_mode_enabled_) {
    return;
  }
  unframed_mode_enabled_ = unframed_mode_enabled;

  if (web_app_frame_toolbar()) {
    web_app_frame_toolbar()->UpdateUnframedModeEnabled();
  }
}

void BrowserView::UpdateWindowManagementPermission(
    content::PermissionResult result) {
  window_management_permission_granted_ =
      result.status == blink::mojom::PermissionStatus::GRANTED;

  // The layout has to update to reflect the unframed mode view change.
  InvalidateLayout();
}

void BrowserView::SetWindowManagementPermissionSubscriptionForUnframedMode(
    content::WebContents* web_contents) {
  content::RenderFrameHost* rfh = web_contents->GetPrimaryMainFrame();
  auto* controller = rfh->GetBrowserContext()->GetPermissionController();

  // Last committed URL is null when PWA is opened from chrome://apps.
  url::Origin origin = url::Origin::Create(web_contents->GetVisibleURL());
  if (origin.opaque()) {
    // Permission check should not be tied to an empty origin. This can happen
    // when opening popups from unframed IWAs.
    return;
  }

  UpdateWindowManagementPermission(
      controller->GetPermissionResultForOriginWithoutContext(
          content::PermissionDescriptorUtil::
              CreatePermissionDescriptorForPermissionType(
                  blink::PermissionType::WINDOW_MANAGEMENT),
          origin));

  // It is safe to bind base::Unretained(this) because WebContents is
  // owned by BrowserView.
  window_management_subscription_ =
      controller->SubscribeToPermissionResultChange(
          content::PermissionDescriptorUtil::
              CreatePermissionDescriptorForPermissionType(
                  blink::PermissionType::WINDOW_MANAGEMENT),
          /*render_process_host*/ nullptr, rfh, origin.GetURL(),
          /*should_include_device_status=*/false,
          base::BindRepeating(&BrowserView::UpdateWindowManagementPermission,
                              base::Unretained(this)));
}

void BrowserView::ToggleWindowControlsOverlayEnabled(base::OnceClosure done) {
  web_app::AppBrowserController::From(browser())
      ->ToggleWindowControlsOverlayEnabled(
          base::BindOnce(&BrowserView::UpdateWindowControlsOverlayEnabled,
                         weak_ptr_factory_.GetWeakPtr())
              .Then(std::move(done)));
}

bool BrowserView::WidgetOwnedByAnchorContainsPoint(
    const gfx::Point& point_in_browser_view_coords) {
  const auto point_in_screen_coords =
      views::View::ConvertPointToScreen(this, point_in_browser_view_coords);

  auto* anchor_widget = GetWidgetForAnchoring();

  views::Widget::Widgets widgets =
      views::Widget::GetAllOwnedWidgets(anchor_widget->GetNativeView());
  return std::ranges::any_of(widgets, [point_in_screen_coords,
                                       anchor_widget](views::Widget* widget) {
    return widget != anchor_widget && widget->IsVisible() &&
           widget->GetWindowBoundsInScreen().Contains(point_in_screen_coords);
  });
}

bool BrowserView::IsUnframedModeEnabled() const {
  return unframed_mode_enabled_ && window_management_permission_granted_;
}

void BrowserView::ShowChromeLabs() {
  CHECK(IsChromeLabsEnabled());
  ChromeLabsCoordinator::From(browser_)->ShowOrHide();
}

views::WebView* BrowserView::GetActiveContentsWebView() {
  return multi_contents_view_->GetActiveContentsView();
}

BrowserView* BrowserView::AsBrowserView() {
  return this;
}

bool BrowserView::AppUsesUnframedMode() const {
  auto* const app_controller = web_app::AppBrowserController::From(browser());
  return app_controller && app_controller->AppUsesUnframedMode();
}

bool BrowserView::AreDraggableRegionsEnabled() const {
  return IsWindowControlsOverlayEnabled() || IsUnframedModeEnabled();
}

void BrowserView::OnFocusBookmarksToolbar() {
  if (bookmark_bar_view_ && bookmark_bar_view_->GetVisible() &&
      bookmark_bar_view_->GetPreferredSize().height() != 0) {
    bookmark_bar_view_->SetPaneFocusAndFocusDefault();
  }
}

void BrowserView::FocusAppMenu() {
  // Chrome doesn't have a traditional menu bar, but it has a menu button in the
  // main toolbar that plays the same role.  If the user presses a key that
  // would typically focus the menu bar, tell the toolbar to focus the menu
  // button.  If the user presses the key again, return focus to the previous
  // location.
  //
  // Not used on the Mac, which has a normal menu bar.
  if (toolbar_->GetAppMenuFocused()) {
    RestoreFocus();
  } else {
    CHECK(!ImmersiveModeController::From(browser())->IsEnabled(),
          base::NotFatalUntil::M162);
    toolbar_->SetPaneFocusAndFocusAppMenu();
  }
}

void BrowserView::TryNotifyWindowBoundsChanged(const gfx::Rect& widget_bounds) {
  if (interactive_resize_in_progress_ || last_widget_bounds_ == widget_bounds) {
    return;
  }

  last_widget_bounds_ = widget_bounds;

  // `extensions::BrowserExtensionWindowController::From()` may be null if we
  // are in the process of creating the Browser. In that case, skip the
  // notification.
  if (auto* const controller =
          extensions::BrowserExtensionWindowController::From(browser())) {
    controller->NotifyWindowBoundsChanged();
  }
}

void BrowserView::OnWidgetVisibilityChanged(views::Widget* widget,
                                            bool visible) {
  UpdateLoadingAnimations(visible);

  if (visible &&
      base::FeatureList::IsEnabled(
          features::kDeferLayoutDuringBrowserStartup) &&
      startup_layout_state_ != StartupLayoutState::kDisabled) {
    // Once the browser window becomes visible for the first time during
    // startup, transition to the disabled state and flush any layouts
    // deferred while invisible to ensure the screen paints with correct
    // bounds. InvalidateLayout() marks the hierarchy dirty, and
    // Widget::LayoutRootViewIfNecessary() lays it out synchronously so that
    // callers or tests inspecting child view bounds immediately after Show()
    // receive up-to-date geometry before the next paint tick.
    startup_layout_state_ = StartupLayoutState::kDisabled;
    if (layout_deferred_while_invisible_) {
      layout_deferred_while_invisible_ = false;
      InvalidateLayout();
      widget->LayoutRootViewIfNecessary();
    }
  }
}

std::optional<bool> BrowserView::GetWebApiWindowResizable() const {
  return resizable_from_web_api_;
}

bool BrowserView::GetCanResize() {
  return CanResize();
}

// TODO(laurila, crbug.com/40276534): Map into new `ui::DisplayState` enum
// instead of `ui::mojom::WindowShowState`.
ui::mojom::WindowShowState BrowserView::GetWindowShowState() const {
  if (IsMaximized()) {
    return ui::mojom::WindowShowState::kMaximized;
  } else if (IsMinimized()) {
    return ui::mojom::WindowShowState::kMinimized;
  } else if (IsFullscreen()) {
    return ui::mojom::WindowShowState::kFullscreen;
  } else {
    return ui::mojom::WindowShowState::kDefault;
  }
}

void BrowserView::SetResizableFromWebApi(std::optional<bool> resizable) {
  // The API is allowed only for PWAs and IWAs
  CHECK(web_app::AppBrowserController::From(browser()));
  if (resizable == resizable_from_web_api_) {
    return;
  }
  resizable_from_web_api_ = resizable;
  NotifyWidgetSizeConstraintsChanged();
  InvalidateLayout();  // To show/hide the maximize button.
}

void BrowserView::SynchronizeRenderWidgetHostVisualPropertiesForMainFrame() {
  if (!base::FeatureList::IsEnabled(
          blink::features::kDesktopPWAsAdditionalWindowingControls)) {
    return;
  }
  content::WebContents* web_contents = GetActiveWebContents();
  if (!web_contents || !web_contents->GetPrimaryMainFrame()) {
    return;
  }

  if (content::RenderWidgetHost* render_widget_host =
          web_contents->GetPrimaryMainFrame()->GetRenderWidgetHost()) {
    render_widget_host->SynchronizeVisualProperties();
  }
}

void BrowserView::NotifyWidgetSizeConstraintsChanged() {
  if (!GetWidget()) {
    return;
  }

  // TODO(crbug.com/40943569): Undo changes in this CL and return to use
  // `WidgetObserver::OnWidgetSizeConstraintsChanged` once zoom levels are
  // refactored so that visual properties can be updated during page load.
  GetWidget()->OnSizeConstraintsChanged();

  // `resizable` @media feature value in renderer needs to be updated.
  SynchronizeRenderWidgetHostVisualPropertiesForMainFrame();
}

void BrowserView::OnWidgetShowStateChanged(views::Widget* widget) {
  // `display-state` @media feature value in renderer needs to be updated.
  SynchronizeRenderWidgetHostVisualPropertiesForMainFrame();
}

void BrowserView::OnWidgetWindowModalVisibilityChanged(views::Widget* widget,
                                                       bool visible) {
#if !BUILDFLAG(IS_MAC)
  // MacOS does not need views window scrim. We use sheets to show window modals
  // (-[NSWindow beginSheet:]), which natively draw a scrim.
  window_scrim_view_->SetVisible(visible);
#endif
}

#if BUILDFLAG(IS_MAC)
void BrowserView::SetMagicanWorkspaceSheetVisible(bool visible) {
  if (window_scrim_view_) {
    window_scrim_view_->SetVisible(visible);
  }
}

base::OnceClosure BrowserView::AcquireMagicanTapeSheet(
    content::WebContents& source,
    base::OnceClosure on_revoked) {
  auto* menu = ProfileMenuCoordinator::From(browser_);
  if (!on_revoked || GetActiveWebContents() != &source ||
      HasMagicanTapeSheet() || (menu && menu->IsShowing())) {
    return {};
  }

  revoke_magican_tape_sheet_ = std::move(on_revoked);
  return base::BindOnce(
      [](base::WeakPtr<BrowserView> view, unsigned generation) {
        if (view && view->magican_tape_sheet_generation_ == generation) {
          view->revoke_magican_tape_sheet_.Reset();
          view->CloseMagicanTapeSheetView();
        }
      },
      GetAsWeakPtr(), ++magican_tape_sheet_generation_);
}

bool BrowserView::ShowMagicanTapeSheet(content::WebContents& source,
                                       const std::string& channel) {
  if (!HasMagicanTapeSheet() || GetActiveWebContents() != &source ||
      magican_tape_sheet_view_ || !window_scrim_view_) {
    return false;
  }

  const GURL url(magican::startup::kTapeKeepSheetUrl);
  auto* profile = browser_->GetProfile();
  content::WebContents::CreateParams params(profile);
  params.site_instance = content::SiteInstance::CreateForURL(profile, url);
  auto contents = content::WebContents::Create(params);
  magican::theme::AssociateThemeWindow(*contents, *browser_,
                                       /*is_picker=*/false);
  auto dismiss = base::BindOnce(&BrowserView::RevokeMagicanTapeSheetIfCurrent,
                                GetAsWeakPtr(), magican_tape_sheet_generation_);
  magican::startup::RegisterTapeKeepSheet(*contents, channel,
                                          std::move(dismiss));

  auto view = std::make_unique<views::WebView>(profile);
  view->SetOwnedWebContents(std::move(contents));
  view->SetAcceleratorHandling(views::WebContentsAcceleratorHandling::kEnabled);
  view->SetOnEscCallback(base::BindRepeating(
      [](base::WeakPtr<BrowserView> owner, unsigned generation) {
        if (!owner) {
          return false;
        }
        base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE,
            base::BindOnce(&BrowserView::RevokeMagicanTapeSheetIfCurrent, owner,
                           generation));
        return true;
      },
      GetAsWeakPtr(), magican_tape_sheet_generation_));
  magican_tape_sheet_view_ = AddChildView(std::move(view));
  magican_tape_sheet_view_->SetPaintToLayer();
  magican_tape_sheet_view_->layer()->SetFillsBoundsOpaquely(false);
  namespace motion = magican::motion;
  const auto level = motion::MotionLevelFor(profile->GetPrefs());
  const auto assembly_delay =
      motion::PanelAssemblyDelay(level, /*premium=*/true);
  const auto panel_duration = motion::DurationFor(level, motion::kDurBase);
  if (assembly_delay.is_zero() || panel_duration <= assembly_delay) {
    magican_tape_sheet_view_->layer()->SetOpacity(1.f);
  } else {
    magican_tape_sheet_view_->layer()->SetOpacity(0.f);
    magican_tape_sheet_paint_observer_ =
        std::make_unique<MagicanTapeSheetPaintObserver>(
            magican_tape_sheet_view_->web_contents(),
            base::BindOnce(&BrowserView::StartMagicanTapeSheetReveal,
                           GetAsWeakPtr(), magican_tape_sheet_generation_));
  }
  magican_tape_sheet_input_block_.emplace(
      source.IgnoreInputEvents(std::nullopt));
  window_scrim_view_->SetCanProcessEventsWithinSubtree(true);
  SetMagicanWorkspaceSheetVisible(true);
  LayoutMagicanTapeSheet();
  magican_tape_sheet_view_->LoadInitialURL(url);
  magican_tape_sheet_view_->RequestFocus();
  return true;
}

void BrowserView::StartMagicanTapeSheetReveal(unsigned generation) {
  if (generation != magican_tape_sheet_generation_ ||
      !magican_tape_sheet_view_) {
    return;
  }
  namespace motion = magican::motion;
  const auto level = motion::MotionLevelFor(browser_->GetProfile()->GetPrefs());
  const auto assembly_delay =
      motion::PanelAssemblyDelay(level, /*premium=*/true);
  const auto panel_duration = motion::DurationFor(level, motion::kDurBase);
  if (assembly_delay.is_zero() || panel_duration <= assembly_delay) {
    magican_tape_sheet_view_->layer()->SetOpacity(1.f);
    return;
  }
  views::AnimationBuilder content;
  content.Once()
      .SetDuration(assembly_delay)
      .SetOpacity(magican_tape_sheet_view_.get(), 0.f)
      .Then()
      .SetDuration(panel_duration - assembly_delay)
      .SetOpacity(magican_tape_sheet_view_.get(), 1.f,
                  gfx::Tween::EASE_OUT_3);
}

void BrowserView::LayoutMagicanTapeSheet() {
  if (magican_tape_sheet_view_) {
    gfx::Rect bounds = GetLocalBounds();
    bounds.Inset(gfx::Insets(20));
    bounds.ClampToCenteredSize(gfx::Size(520, 620));
    magican_tape_sheet_view_->SetBoundsRect(bounds);
  }
}

void BrowserView::CloseMagicanTapeSheetView() {
  magican_tape_sheet_paint_observer_.reset();
  if (magican_tape_sheet_view_) {
    auto* view = magican_tape_sheet_view_.get();
    magican_tape_sheet_view_ = nullptr;
    RemoveChildViewT(view);
    magican_tape_sheet_input_block_.reset();
    if (window_scrim_view_) {
      window_scrim_view_->SetCanProcessEventsWithinSubtree(false);
    }
    SetMagicanWorkspaceSheetVisible(false);
  }
}

bool BrowserView::HasMagicanTapeSheet() const {
  return !revoke_magican_tape_sheet_.is_null();
}

void BrowserView::RevokeMagicanTapeSheetIfCurrent(unsigned generation) {
  if (magican_tape_sheet_generation_ == generation) {
    RevokeMagicanTapeSheet();
  }
}

void BrowserView::RevokeMagicanTapeSheet() {
  if (HasMagicanTapeSheet()) {
    std::move(revoke_magican_tape_sheet_).Run();
  }
}
#endif

void BrowserView::TitleWasSet(content::NavigationEntry* entry) {
  UpdateAccessibleNameForRootView();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (notifiers_ && web_contents() == GetActiveWebContents()) {
    UpdateNotifiersCapture();
  }
#endif
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
void BrowserView::DidStartNavigation(
    content::NavigationHandle* navigation_handle) {
  if (notifiers_ && navigation_handle->IsInPrimaryMainFrame()) {
    notifiers_->InvalidatePage();
  }
}
#endif

void BrowserView::DidFinishNavigation(
    content::NavigationHandle* navigation_handle) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (notifiers_ && navigation_handle->IsInPrimaryMainFrame()) {
    // A pause belongs to the document it was made on. Read the Ear again
    // first, so the geometry InvalidatePage sends does not carry a pause the
    // new document never had.
    UpdateNotifiersCapture();
    notifiers_->InvalidatePage();
  }
#endif
  if (!navigation_handle->IsInPrimaryMainFrame() ||
      !navigation_handle->HasCommitted()) {
    return;
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  CancelComposerAddressTravel();
#endif
  ApplyLeftLoomDefault(navigation_handle->GetURL());
  MaybeHandoffStandaloneLoom();

  if (AppUsesUnframedMode() && !window_management_subscription_) {
    SetWindowManagementPermissionSubscriptionForUnframedMode(
        navigation_handle->GetWebContents());
  }
}

void BrowserView::TouchModeChanged() {
#if BUILDFLAG(IS_CHROMEOS)
  if (ui::TouchUiController::Get()->touch_ui()) {
    ReparentTabStripAndWebAppViewsToTopContainer(
        TabStripAndWebAppViewsReparentedState::kTouchMode);
  } else {
    ReparentTabStripAndWebAppViewsToBrowserView(
        TabStripAndWebAppViewsReparentedState::kTouchMode);
  }
#endif  // BUILDFLAG(IS_CHROMEOS)
}

void BrowserView::MaybeShowReadingListInSidePanelIPH() {
  // TODO(dfried): This promo is potentially superfluous since the pref is never
  // set; remove.
  const PrefService* const pref_service = browser()->GetProfile()->GetPrefs();
  if (pref_service &&
      pref_service->GetBoolean(
          reading_list::prefs::kReadingListDesktopFirstUseExperienceShown)) {
    BrowserUserEducationInterface::From(browser())->MaybeShowFeaturePromo(
        feature_engagement::kIPHReadingListInSidePanelFeature);
  }
}

bool BrowserView::IsBookmarkBarVisible() const {
  if (!WindowFeatureController::From(browser_)->SupportsWindowFeature(
          WindowFeatureController::WindowFeature::kFeatureBookmarkBar)) {
    return false;
  }
  if (!bookmark_bar_view_) {
    return false;
  }
  if (!bookmark_bar_view_->parent()) {
    return false;
  }
  if (bookmark_bar_view_->GetPreferredSize().height() == 0) {
    return false;
  }
#if !BUILDFLAG(IS_CHROMEOS)
  auto* const immersive_mode_controller =
      ImmersiveModeController::From(browser());
  if (immersive_mode_controller->IsEnabled() &&
      !immersive_mode_controller->IsRevealed()) {
    return false;
  }
#endif  // !BUILDFLAG(IS_CHROMEOS)
  return true;
}

bool BrowserView::IsBookmarkBarAnimating() const {
  return bookmark_bar_view_.get() &&
         bookmark_bar_view_->size_animation().is_animating();
}

bool BrowserView::IsTabStripEditable() const {
  return tab_strip_view()->IsTabStripEditable();
}

void BrowserView::DisableTabStripEditingForTesting() {
  tab_strip_view()->DisableTabStripEditingForTesting();  // IN-TEST
}

bool BrowserView::IsToolbarVisible() const {
#if BUILDFLAG(IS_MAC)
  // Immersive full screen makes it possible to display the toolbar when
  // kShowFullscreenToolbar is not set.
  if (!WindowFeatureController::From(browser())
           ->UsesImmersiveFullscreenMode()) {
    if (IsFullscreen() &&
        !fullscreen_utils::IsAlwaysShowToolbarEnabled(browser())) {
      return false;
    }
  }
#endif

  // It's possible to reach here before we've been notified of being added to a
  // widget, so |toolbar_| is still null.  Return false in this case so callers
  // don't assume they can access the toolbar yet.
  return (WindowFeatureController::From(browser_)->SupportsWindowFeature(
              WindowFeatureController::WindowFeature::kFeatureToolbar) ||
          WindowFeatureController::From(browser_)->SupportsWindowFeature(
              WindowFeatureController::WindowFeature::kFeatureLocationBar)) &&
         toolbar_;
}

bool BrowserView::IsToolbarShowing() const {
  return GetTabStripVisible();
}

bool BrowserView::IsLocationBarVisible() const {
  return WindowFeatureController::From(browser_)->SupportsWindowFeature(
             WindowFeatureController::WindowFeature::kFeatureLocationBar) &&
         GetLocationBar()->IsVisible();
}

void BrowserView::ShowUpdateChromeDialog() {
  UpdateRecommendedMessageBox::Show(GetNativeWindow());
}

void BrowserView::ShowIntentPickerBubble(
    std::vector<IntentPickerBubbleView::AppInfo> app_info,
    bool show_stay_in_chrome,
    bool show_remember_selection,
    apps::IntentPickerBubbleType bubble_type,
    const std::optional<url::Origin>& initiating_origin,
    IntentPickerResponse callback) {
  toolbar_->ShowIntentPickerBubble(std::move(app_info), show_stay_in_chrome,
                                   show_remember_selection, bubble_type,
                                   initiating_origin, std::move(callback));
}

void BrowserView::ShowBookmarkBubble(const GURL& url, bool already_bookmarked) {
  toolbar_->ShowBookmarkBubble(url, already_bookmarked);
}

#if BUILDFLAG(IS_CHROMEOS)
void BrowserView::ToggleMultitaskMenu() {
  auto* frame_view =
      views::AsViewClass<BrowserFrameViewChromeOS>(GetFrameView());
  if (!frame_view) {
    return;
  }
  auto* size_button = static_cast<chromeos::FrameSizeButton*>(
      frame_view->caption_button_container()->size_button());
  if (size_button && size_button->GetVisible()) {
    size_button->ToggleMultitaskMenu();
  }
}
#endif  // BUILDFLAG(IS_CHROMEOS)

ShowTranslateBubbleResult BrowserView::ShowTranslateBubble(
    content::WebContents* web_contents,
    translate::TranslateStep step,
    const std::string& source_language,
    const std::string& target_language,
    translate::TranslateErrors error_type,
    bool is_user_gesture) {
  views::View* contents_view = GetActiveContentsWebView();

  if (contents_view->HasFocus() && !GetLocationBar()->IsMouseHovered() &&
      web_contents->IsFocusedElementEditable()) {
    return ShowTranslateBubbleResult::kEditableFieldIsActive;
  }

  ChromeTranslateClient::FromWebContents(web_contents)
      ->GetTranslateManager()
      ->GetLanguageState()
      ->SetTranslateEnabled(true);

  if (IsMinimized()) {
    return ShowTranslateBubbleResult::kBrowserWindowMinimized;
  }

  std::optional<ui::ElementIdentifier> highlight_element =
      kTranslatePageActionElementId;

  views::BubbleAnchor anchor =
      toolbar_button_provider()->GetBubbleAnchor(kActionShowTranslate);
  if (bubble_anchor_util::IsHighlightable(anchor)) {
    // No need for a separate highlight.
    highlight_element = std::nullopt;
  }
  CHECK_DEREF(TranslateBubbleController::From(browser_.get()))
      .ShowTranslateBubble(web_contents, anchor, highlight_element, step,
                           source_language, target_language, error_type,
                           is_user_gesture ? TranslateBubbleView::USER_GESTURE
                                           : TranslateBubbleView::AUTOMATIC);

  return ShowTranslateBubbleResult::kSuccess;
}

DownloadBubbleUIController* BrowserView::GetDownloadBubbleUIController() {
#if !BUILDFLAG(IS_CHROMEOS)
  if (auto* download_controller =
          DownloadToolbarUIController::From(browser_.get())) {
    return download_controller->bubble_controller();
  }
#endif
  return nullptr;
}

void BrowserView::ConfirmBrowserCloseWithPendingDownloads(
    int download_count,
    UnloadController::DownloadCloseType dialog_type,
    base::OnceCallback<void(bool)> callback) {
  // The dialog eats mouse events which results in the close button
  // getting stuck in the hover state. Reset the window controls to
  // prevent this.
  browser_widget()->non_client_view()->ResetWindowControls();
  DownloadInProgressDialogView::Show(GetNativeWindow(), download_count,
                                     dialog_type, std::move(callback));
}

void BrowserView::UserChangedTheme(BrowserThemeChangeType theme_change_type) {
  browser_widget()->UserChangedTheme(theme_change_type);
  // Because the theme change may cause the browser frame to be regenerated,
  // which can mess with tutorials (which expect their bubble anchors to remain
  // visible), this event is sent after the theme change. It can be used to
  // advance a tutorial that expects a theme change.
  if (theme_change_type == BrowserThemeChangeType::kBrowserTheme) {
    views::ElementTrackerViews::GetInstance()->NotifyCustomEvent(
        kBrowserThemeChangedEventId, this);
  }
}

void BrowserView::ShowAppMenu() {
  auto* control = ToolbarButtonProvider::From(browser_)->GetAppMenuControl();
  if (!control) {
    return;
  }

  // Keep the top-of-window views revealed as long as the app menu is visible.
  std::unique_ptr<ImmersiveRevealedLock> revealed_lock =
      ImmersiveModeController::From(browser())->GetRevealedLock(
          ImmersiveModeController::ANIMATE_REVEAL_NO);

  control->ShowMenu();
}

content::KeyboardEventProcessingResult BrowserView::PreHandleKeyboardEvent(
    const NativeWebKeyboardEvent& event) {
  if ((event.GetType() != blink::WebInputEvent::Type::kRawKeyDown) &&
      (event.GetType() != blink::WebInputEvent::Type::kKeyUp)) {
    return content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

  views::FocusManager* focus_manager = GetFocusManager();
  CHECK(focus_manager, base::NotFatalUntil::M162);

  if (focus_manager->shortcut_handling_suspended()) {
    return content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

  ui::Accelerator accelerator =
      ui::GetAcceleratorFromNativeWebKeyboardEvent(event);

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (event.GetType() == blink::WebInputEvent::Type::kRawKeyDown &&
      magican::startup::ShouldYieldVibeDevTerminalShortcut(*browser_,
                                                           accelerator)) {
    return content::KeyboardEventProcessingResult::NOT_HANDLED_IS_SHORTCUT;
  }
#endif

  // What we have to do here is as follows:
  // - If the |browser_| is for an app, do nothing.
  // - On CrOS if |accelerator| is deprecated, we allow web contents to consume
  //   it if needed.
  // - If the |browser_| is not for an app, and the |accelerator| is not
  //   associated with the browser (e.g. an Ash shortcut), process it.
  // - If the |browser_| is not for an app, and the |accelerator| is associated
  //   with the browser, and it is a reserved one (e.g. Ctrl+w), process it.
  // - If the |browser_| is not for an app, and the |accelerator| is associated
  //   with the browser, and it is not a reserved one, do nothing.

  if (browser_->GetType() == BrowserWindowInterface::Type::TYPE_APP ||
      browser_->GetType() == BrowserWindowInterface::Type::TYPE_APP_POPUP) {
    // Let all keys fall through to a v1 app's web content, even accelerators.
    // We don't use NOT_HANDLED_IS_SHORTCUT here. If we do that, the app
    // might not be able to see a subsequent Char event. See
    // blink::WidgetBaseInputHandler::HandleInputEvent for details.
    return content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

#if BUILDFLAG(IS_CHROMEOS)
  if (ash::AcceleratorController::Get()->IsDeprecated(accelerator)) {
    return (event.GetType() == blink::WebInputEvent::Type::kRawKeyDown)
               ? content::KeyboardEventProcessingResult::NOT_HANDLED_IS_SHORTCUT
               : content::KeyboardEventProcessingResult::NOT_HANDLED;
  }
#endif  // BUILDFLAG(IS_CHROMEOS)

  content::KeyboardEventProcessingResult result =
      browser_widget_->PreHandleKeyboardEvent(event);
  if (result != content::KeyboardEventProcessingResult::NOT_HANDLED) {
    return result;
  }

  int id;
  if (!FindCommandIdForAccelerator(accelerator, &id)) {
    // |accelerator| is not a browser command, it may be handled by ash (e.g.
    // F4-F10). Report if we handled it.
    if (focus_manager->ProcessAccelerator(accelerator)) {
      return content::KeyboardEventProcessingResult::HANDLED;
    }
    // Otherwise, it's not an accelerator.
    return content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

  // If it's a known browser command, we decide whether to consume it now, i.e.
  // reserved by browser.
  chrome::BrowserCommandController* controller =
      chrome::BrowserCommandController::From(browser_);
  // Executing the command may cause |this| object to be destroyed.
  if (controller->IsReservedCommandOrKey(id, event)) {
    UpdateAcceleratorMetrics(accelerator, id);
    return focus_manager->ProcessAccelerator(accelerator)
               ? content::KeyboardEventProcessingResult::HANDLED
               : content::KeyboardEventProcessingResult::NOT_HANDLED;
  }

  // BrowserView does not register RELEASED accelerators. So if we can find the
  // command id from |accelerator_table_|, it must be a keydown event. This
  // DCHECK ensures we won't accidentally return NOT_HANDLED for a later added
  // RELEASED accelerator in BrowserView.
  CHECK_EQ(event.GetType(), blink::WebInputEvent::Type::kRawKeyDown,
           base::NotFatalUntil::M162);
  // |accelerator| is a non-reserved browser shortcut (e.g. Ctrl+f).
  return content::KeyboardEventProcessingResult::NOT_HANDLED_IS_SHORTCUT;
}

void BrowserView::PreHandleDragUpdate(const content::DropData& drop_data,
                                      const gfx::PointF& point) {
  if (multi_contents_view_->IsDragAndDropEnabled()) {
    // Read the split state from the active tab because when BrowserView is in
    // full screen it may not be rendering a split, even though the active tab
    // is in a split.
    const bool is_in_split_view =
        browser_->GetTabStripModel()->GetActiveTab()->IsSplit();
    const gfx::Point point_in_multi_contents_view =
        views::View::ConvertPointToTarget(GetActiveContentsContainerView(),
                                          multi_contents_view_,
                                          gfx::ToRoundedPoint(point));
    multi_contents_view_->drop_target_controller().OnWebContentsDragUpdate(
        drop_data, point_in_multi_contents_view, is_in_split_view);
  }
}

void BrowserView::PreHandleDragExit() {
  if (multi_contents_view_->IsDragAndDropEnabled()) {
    multi_contents_view_->drop_target_controller().OnWebContentsDragExit();
  }
}

void BrowserView::HandleDragEnded() {
  if (multi_contents_view_->IsDragAndDropEnabled()) {
    multi_contents_view_->drop_target_controller().OnWebContentsDragEnded();
  }
}

bool BrowserView::HandleKeyboardEvent(const NativeWebKeyboardEvent& event) {
  if (browser_widget_->HandleKeyboardEvent(event)) {
    return true;
  }

  return unhandled_keyboard_event_handler_.HandleKeyboardEvent(
      event, GetFocusManager());
}

#if BUILDFLAG(IS_MAC)
namespace {
remote_cocoa::mojom::CutCopyPasteCommand CommandFromBrowserCommand(
    int command_id) {
  if (command_id == IDC_CUT) {
    return remote_cocoa::mojom::CutCopyPasteCommand::kCut;
  }
  if (command_id == IDC_COPY) {
    return remote_cocoa::mojom::CutCopyPasteCommand::kCopy;
  }
  CHECK_EQ(command_id, IDC_PASTE);
  return remote_cocoa::mojom::CutCopyPasteCommand::kPaste;
}

}  // namespace
#endif

void BrowserView::Cut() {
  base::RecordAction(UserMetricsAction("Cut"));
  CutCopyPaste(IDC_CUT);
}
void BrowserView::Copy() {
  base::RecordAction(UserMetricsAction("Copy"));
  CutCopyPaste(IDC_COPY);
}
void BrowserView::Paste() {
  base::RecordAction(UserMetricsAction("Paste"));
  CutCopyPaste(IDC_PASTE);
}

// TODO(devint): http://b/issue?id=1117225 Cut, Copy, and Paste are always
// enabled in the page menu regardless of whether the command will do
// anything. When someone selects the menu item, we just act as if they hit
// the keyboard shortcut for the command by sending the associated key press
// to windows. The real fix to this bug is to disable the commands when they
// won't do anything. We'll need something like an overall clipboard command
// manager to do that.
void BrowserView::CutCopyPaste(int command_id) {
#if BUILDFLAG(IS_MAC)
  auto command = CommandFromBrowserCommand(command_id);
  auto* application_host =
      GetWidget() ? remote_cocoa::ApplicationHost::GetForNativeView(
                        GetWidget()->GetNativeView())
                  : nullptr;
  if (application_host) {
    application_host->GetApplication()->ForwardCutCopyPaste(command);
  } else {
    remote_cocoa::ApplicationBridge::ForwardCutCopyPasteToNSApp(command);
  }
#else
  // If a WebContents is focused, call its member method.
  //
  // We could make WebContents register accelerators and then just use the
  // plumbing for accelerators below to dispatch these, but it's not clear
  // whether that would still allow keypresses of ctrl-X/C/V to be sent as
  // key events (and not accelerators) to the WebContents so it can give the web
  // page a chance to override them.
  WebContents* contents = browser_->GetTabStripModel()->GetActiveWebContents();
  if (contents) {
    void (WebContents::*method)();
    if (command_id == IDC_CUT) {
      method = &content::WebContents::Cut;
    } else if (command_id == IDC_COPY) {
      method = &content::WebContents::Copy;
    } else {
      method = &content::WebContents::Paste;
    }
    if (DoCutCopyPasteForWebContents(contents, method)) {
      return;
    }

    WebContents* devtools =
        DevToolsWindow::GetInTabWebContents(contents, nullptr);
    if (devtools && DoCutCopyPasteForWebContents(devtools, method)) {
      return;
    }
  }

  // If a native View (such as the Omnibox or FindBar) is focused, execute the
  // accelerator directly on it rather than processing through FocusManager
  // (which would re-enter BrowserView and ActionItems).
  views::View* focused_view = GetFocusManager()->GetFocusedView();
  if (focused_view) {
    ui::Accelerator accelerator;
    if (GetAccelerator(command_id, &accelerator) &&
        focused_view->CanHandleAccelerators() &&
        focused_view->AcceleratorPressed(accelerator)) {
      return;
    }
  }
#endif  // BUILDFLAG(IS_MAC)
}

std::unique_ptr<FindBar> BrowserView::CreateFindBar() {
  return std::make_unique<FindBarHost>(FindBarOwner::From(browser_.get()));
}

WebContentsModalDialogHost* BrowserView::GetWebContentsModalDialogHost() {
  return GetBrowserViewLayout()->GetWebContentsModalDialogHost();
}

WebContentsModalDialogHost* BrowserView::GetWebContentsModalDialogHostFor(
    content::WebContents* web_contents) {
  ContentsContainerView* const contents_container_view =
      multi_contents_view_->GetContentsContainerViewFor(web_contents);
  // `contents_container_view` can be null in cases where a modal dialog is
  // being created for a tab that was just created but isn't attached to the
  // view yet.
  if (contents_container_view) {
    return contents_container_view->web_contents_modal_dialog_host();
  } else {
    return GetActiveContentsContainerView()->web_contents_modal_dialog_host();
  }
}

BookmarkBarView* BrowserView::GetBookmarkBarView() const {
  return bookmark_bar_view_.get();
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
void BrowserView::ToggleMagicanThemePicker() {
  if (toolbar_) {
    toolbar_->ToggleMagicanThemePicker();
  }
}
#endif

LocationBarView* BrowserView::GetLocationBarView() const {
  return toolbar_ ? toolbar_->location_bar_view() : nullptr;
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, TabStripModelObserver implementation:

void BrowserView::OnSplitTabChanged(const SplitTabChange& change) {
  switch (change.type) {
    case SplitTabChange::Type::kAdded: {
      const tabs::TabInterface* active_tab =
          browser_->GetTabStripModel()->GetActiveTab();
      if (active_tab->IsSplit()) {
        ShowSplitView(GetActiveContentsWebView()->HasFocus() ||
                      !GetFocusManager()->GetFocusedView());
      }
      break;
    }

    case SplitTabChange::Type::kVisualsChanged: {
      const tabs::TabInterface* active_tab =
          browser_->GetTabStripModel()->GetActiveTab();

      if (active_tab->GetSplit() == change.split_id) {
        multi_contents_view_->UpdateSplitVisualData(
            change.GetVisualsChange()->new_visual_data());
      }

      if (change.GetVisualsChange()->reason() ==
          SplitTabChange::SplitVisualChangeReason::kLayoutUpdated) {
        gfx::Range split_indices_range = browser_->GetTabStripModel()
                                             ->GetSplitData(change.split_id)
                                             ->GetIndexRange();
        for (size_t i = split_indices_range.start();
             i < split_indices_range.end(); ++i) {
          UpdateAccessibleNameForTabAt(i);
        }
      }
      break;
    }

    case SplitTabChange::Type::kContentsChanged: {
      const tabs::TabInterface* active_tab =
          browser_->GetTabStripModel()->GetActiveTab();

      if (active_tab->GetSplit() == change.split_id) {
        multi_contents_view_->SwapContentsInSplitView();
      }
      break;
    }

    case SplitTabChange::Type::kRemoved: {
      content::WebContents* active_web_contents =
          multi_contents_view_->GetActiveContentsView()->web_contents();

      if (std::any_of(change.GetRemovedChange()->tabs().begin(),
                      change.GetRemovedChange()->tabs().end(),
                      [active_web_contents](
                          const std::pair<tabs::TabInterface*, int>& pair) {
                        return pair.first->GetContents() == active_web_contents;
                      })) {
        HideSplitView();
      }
      break;
    }
  }

  // TabDialogManager handles updates based on web contents resizing.
  if (change.type != SplitTabChange::Type::kVisualsChanged) {
    UpdateTabModalDialogHost();
  }
}

void BrowserView::OnTabChangedAt(tabs::TabInterface* tab,
                                 TabChangeType change_type) {
  content::WebContents* contents = tab->GetContents();

  if (change_type != TabChangeType::kLoadingOnly || contents->IsLoading()) {
    return;
  }

  if (contents != GetActiveWebContents()) {
    return;
  }

  UpdateAccessibleURLForRootView(contents->GetURL());
}

void BrowserView::OnTabBlockedStateChanged(tabs::TabInterface* tab) {
  if (auto* container = multi_contents_view_->GetContentsContainerViewFor(
          tab->GetContents())) {
    container->contents_view()->UpdateIsBlockedByModal();
  }
}

void BrowserView::OnTerminalLookChanged() {
  const bool terminal = magican::theme::UsesTerminalLook(browser_);
  if (terminal_look_ == terminal) {
    return;
  }
  terminal_look_ = terminal;
  TabStyle::SetTerminalLookForView(*this, terminal);
  RefreshTerminalTabs(/*refresh_group_geometry=*/true);
  if (horizontal_tab_strip_region_view_) {
    if (auto* strip_view =
            horizontal_tab_strip_region_view_->GetTabStripView()) {
      strip_view->InvalidateLayout();
    }
    horizontal_tab_strip_region_view_->InvalidateLayout();
  }
  if (toolbar_) {
    toolbar_->RefreshTerminalLook();
  }
}

void BrowserView::RefreshTerminalTabs(bool refresh_group_geometry) {
  const auto visit = [refresh_group_geometry](const auto& self,
                                              views::View* view) -> void {
    if (!view) {
      return;
    }
    if (auto* tab = views::AsViewClass<Tab>(view)) {
      tab->RefreshTerminalLook();
    } else if (auto* tab_view = views::AsViewClass<TabView>(view)) {
      tab_view->RefreshTerminalLook();
    } else if (auto* header = views::AsViewClass<TabGroupHeader>(view)) {
      if (refresh_group_geometry) {
        header->VisualsChanged();
      }
    } else {
      for (views::View* child : view->children()) {
        self(self, child);
      }
    }
  };
  visit(visit, horizontal_tab_strip_region_view_);
  visit(visit, vertical_tab_strip_region_view_);
}

void BrowserView::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (terminal_look_ && change.type() != TabStripModelChange::kSelectionOnly) {
    RefreshTerminalTabs();
  }
  // When the active tab changes, elements in the omnibox can change, which
  // can change its preferred size. Re-lay-out the toolbar to reflect the
  // possible change.
  if (selection.active_tab_changed()) {
#if BUILDFLAG(IS_MAC)
    RevokeMagicanTapeSheet();
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
    CancelComposerAddressTravel();
#endif
    toolbar_->InvalidateLayout();

    // Update the accessible URL when the selected tab changes. This ensures
    // that the accessibility document URL is updated for both keyboard and
    // mouse tab switching, not just when tabs finish loading.
    WebContents* active_contents = GetActiveWebContents();
    if (active_contents) {
      UpdateAccessibleURLForRootView(active_contents->GetURL());
    }
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (notifiers_ && (change.type() == TabStripModelChange::kRemoved ||
                     change.type() == TabStripModelChange::kReplaced)) {
    UpdateNotifiersCapture();
  }
#endif

  if (change.type() != TabStripModelChange::kInserted) {
    return;
  }

  for ([[maybe_unused]] const auto& contents : change.GetInsert()->contents) {
#if defined(USE_AURA)
    // WebContents inserted in tabs might not have been added to the root
    // window yet. Per http://crbug.com/41089037 add them now since drawing the
    // WebContents requires root window specific data - information about
    // the screen the WebContents is drawn on, for example.
    if (!contents.contents->GetNativeView()->GetRootWindow()) {
      aura::Window* window = contents.contents->GetNativeView();
      aura::Window* root_window = GetNativeWindow()->GetRootWindow();
      aura::client::ParentWindowWithContext(window, root_window,
                                            root_window->GetBoundsInScreen(),
                                            display::kInvalidDisplayId);
      CHECK(contents.contents->GetNativeView()->GetRootWindow(),
            base::NotFatalUntil::M162);
    }
#endif
    multi_contents_view_->ExecuteOnEachVisibleContentsView(
        base::BindRepeating([](ContentsWebView* contents_view) {
          contents_view->GetWebContentsCloseHandler()->TabInserted();
        }));
  }

  UpdateAccessibleNameForRootView();
}

void BrowserView::TabStripEmpty() {
  // Make sure all optional UI is removed before we are destroyed, otherwise
  // there will be consequences (since our view hierarchy will still have
  // references to freed views).
  UpdateUIForContents(nullptr);
}

void BrowserView::WillCloseAllTabs(TabStripModel* tab_strip_model) {
  multi_contents_view_->ExecuteOnEachVisibleContentsView(
      base::BindRepeating([](ContentsWebView* contents_view) {
        contents_view->GetWebContentsCloseHandler()->WillCloseAllTabs();
      }));
}

void BrowserView::CloseAllTabsStopped(TabStripModel* tab_strip_model,
                                      CloseAllStoppedReason reason) {
  if (reason != kCloseAllCanceled) {
    return;
  }
  multi_contents_view_->ExecuteOnEachVisibleContentsView(
      base::BindRepeating([](ContentsWebView* contents_view) {
        contents_view->GetWebContentsCloseHandler()->CloseAllTabsCanceled();
      }));
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, ui::AcceleratorProvider implementation:

bool BrowserView::GetAcceleratorForCommandId(
    int command_id,
    ui::Accelerator* accelerator) const {
  // Let's let the ToolbarView own the canonical implementation of this method.
  return toolbar_->GetAcceleratorForCommandId(command_id, accelerator);
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, views::WidgetDelegate implementation:

bool BrowserView::CanResize() const {
  return WidgetDelegate::CanResize() &&
         GetWebApiWindowResizable().value_or(true);
}

bool BrowserView::CanFullscreen() const {
  return WidgetDelegate::CanFullscreen() &&
         GetWebApiWindowResizable().value_or(true);
}

bool BrowserView::CanMaximize() const {
  return WidgetDelegate::CanMaximize() &&
         GetWebApiWindowResizable().value_or(true);
}

bool BrowserView::CanActivate() const {
  javascript_dialogs::AppModalDialogQueue* queue =
      javascript_dialogs::AppModalDialogQueue::GetInstance();
  if (!queue->active_dialog() || !queue->active_dialog()->view() ||
      !queue->active_dialog()->view()->IsShowing()) {
    return true;
  }

  // If another browser is app modal, flash and activate the modal browser. This
  // has to be done in a post task, otherwise if the user clicked on a window
  // that doesn't have the modal dialog the windows keep trying to get the focus
  // from each other on Windows. http://crbug.com/40256884.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&BrowserView::ActivateAppModalDialog,
                                weak_ptr_factory_.GetWeakPtr()));
  return false;
}

std::u16string BrowserView::GetWindowTitle() const {
  std::u16string title =
      WindowMetadataController::From(browser_.get())
          ->GetWindowTitleForCurrentTab(true /* include_app_name */);
#if BUILDFLAG(IS_MAC)
  bool any_tab_playing_audio = false;
  bool any_tab_playing_muted_audio = false;
  GetAnyTabAudioStates(browser_.get(), &any_tab_playing_audio,
                       &any_tab_playing_muted_audio);
  if (any_tab_playing_audio) {
    title = l10n_util::GetStringFUTF16(IDS_WINDOW_AUDIO_PLAYING_MAC, title,
                                       u"\U0001F50A");
  } else if (any_tab_playing_muted_audio) {
    title = l10n_util::GetStringFUTF16(IDS_WINDOW_AUDIO_MUTING_MAC, title,
                                       u"\U0001F507");
  }
#endif
  return title;
}

std::u16string BrowserView::GetAccessibleWindowTitle() const {
  // If there is a focused and visible tab-modal dialog, report the dialog's
  // title instead of the page title.
  views::Widget* tab_modal =
      views::ViewAccessibilityUtils::GetFocusedChildWidgetForAccessibility(
          this);
  if (tab_modal) {
    return tab_modal->widget_delegate()->GetAccessibleWindowTitle();
  }

  return GetAccessibleWindowTitleForChannelAndProfile(chrome::GetChannel(),
                                                      browser_->GetProfile());
}

std::u16string BrowserView::GetAccessibleWindowTitleForChannelAndProfile(
    version_info::Channel channel,
    Profile* profile) const {
  // Start with the tab title, which includes properties of the tab
  // like playing audio or network error.
  int active_index = browser_->GetTabStripModel()->active_index();
  std::u16string title;
  if (active_index > -1) {
    title = tabs::GetAccessibleTabLabel(
        browser_->GetTabStripModel()->GetActiveTab(),
        /*is_for_tab=*/false);
  } else {
    title = WindowMetadataController::From(browser_.get())
                ->GetWindowTitleForCurrentTab(false /* include_app_name */);
  }

  // Add the name of the browser, unless this is an app window.
  if (browser()->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL ||
      browser()->GetType() == BrowserWindowInterface::Type::TYPE_POPUP) {
    int message_id;
    switch (channel) {
      case version_info::Channel::CANARY:
        message_id = IDS_ACCESSIBLE_CANARY_BROWSER_WINDOW_TITLE_FORMAT;
        break;
      case version_info::Channel::DEV:
        message_id = IDS_ACCESSIBLE_DEV_BROWSER_WINDOW_TITLE_FORMAT;
        break;
      case version_info::Channel::BETA:
        message_id = IDS_ACCESSIBLE_BETA_BROWSER_WINDOW_TITLE_FORMAT;
        break;
      default:
        // Stable or unknown.
        message_id = IDS_ACCESSIBLE_BROWSER_WINDOW_TITLE_FORMAT;
        break;
    }
    title = l10n_util::GetStringFUTF16(message_id, title);
  }

  // Finally annotate with the user - add Incognito or guest if it's an
  // incognito or guest window, otherwise use the avatar name.
  ProfileManager* profile_manager = g_browser_process->profile_manager();
  if (profile->IsGuestSession()) {
    title = l10n_util::GetStringFUTF16(IDS_ACCESSIBLE_GUEST_WINDOW_TITLE_FORMAT,
                                       title);
  } else if (profile->IsIncognitoProfile()) {
    title = l10n_util::GetStringFUTF16(
        IDS_ACCESSIBLE_INCOGNITO_WINDOW_TITLE_FORMAT, title);
  } else if (profile->IsEnterpriseIsolatedModeProfile()) {
    title = l10n_util::GetStringFUTF16(
        IDS_ACCESSIBLE_ISOLATED_WINDOW_TITLE_FORMAT, title);
  } else if (!profile->IsOffTheRecord() &&
             profile_manager->GetNumberOfProfiles() > 1) {
    std::u16string profile_name =
        profiles::GetAvatarNameForProfile(profile->GetPath());
    if (!profile_name.empty()) {
      title = l10n_util::GetStringFUTF16(
          IDS_ACCESSIBLE_WINDOW_TITLE_WITH_PROFILE_FORMAT, title, profile_name);
    }
  }

  return title;
}

std::vector<views::NativeViewHost*>
BrowserView::GetNativeViewHostsForTopControlsSlide() {
  std::vector<views::NativeViewHost*> results;

  for (auto* contents_web_view : GetAllVisibleContentsWebViews()) {
    results.push_back(contents_web_view->holder());
  }

  return results;
}

void BrowserView::ReparentTopContainerForStartOfImmersive() {
  top_container()->SetPaintToLayer();
  top_container()->layer()->SetFillsBoundsOpaquely(false);

  ReparentTabStripAndWebAppViewsToTopContainer(
      TabStripAndWebAppViewsReparentedState::kImmersiveMode);

  CHECK(overlay_view_tracker_);

  // Note: while `BrowserViewLayout` is responsible for positioning controls in
  // the top container, these controls can still internally invalidate. When the
  // top container is not in the browser view, invalidations are not propagated
  // up to the browser view, and the layout is not triggered.
  //
  // Therefore, let the top container lay itself out when it is not parented to
  // the browser view.
  //
  // A more correct solution would be to let invalidations in the top container
  // transfer over to the browser. See https://crbug.com/520458975 for analysis.
  if (!Contains(overlay_view_tracker_.view())) {
    top_container()->SetProperty(views::kViewDoesNotLayOutChildren, false);
  }

  overlay_view_tracker_.view()->AddChildView(top_container());

  overlay_view_tracker_.view()->SetVisible(true);
}

void BrowserView::ReparentTopContainerForEndOfImmersive() {
  if (top_container()->parent() == this && tab_strip_view()->parent() == this) {
    return;
  }

  overlay_view_tracker_.view()->SetVisible(false);
  top_container()->DestroyLayer();

  // The top container must be placed in the same position before the
  // reparenting to maintain the correct Z-order to ensure it can receive mouse
  // events. See crbug.com/454852658.
  CHECK(top_container_insertion_index_, base::NotFatalUntil::M162);
  AddChildViewAt(top_container_.get(), top_container_insertion_index_.value());

  ReparentTabStripAndWebAppViewsToBrowserView(
      TabStripAndWebAppViewsReparentedState::kImmersiveMode);

  EnsureFocusOrder();

  // See comment in `ReparentTopContainerForStartOfImmersive()`; this isn't
  // strictly necessary on all platforms but doesn't break anything either as
  // this is the default state.
  top_container()->SetProperty(views::kViewDoesNotLayOutChildren, true);
}

void BrowserView::ReparentTabStripAndWebAppViewsToTopContainer(
    TabStripAndWebAppViewsReparentedState mode) {
  const bool needs_reparenting = tab_strip_web_apps_reparented_state_.empty();
  tab_strip_web_apps_reparented_state_.Put(mode);

  if (!needs_reparenting) {
    return;
  }

#if BUILDFLAG(IS_MAC)
  if (!WindowFeatureController::From(browser())
           ->UsesImmersiveFullscreenTabbedMode()) {
    top_container()->AddChildViewAt(horizontal_tab_strip_region_view_.get(), 0);
  }
#endif  // BUILDFLAG(IS_MAC)

#if BUILDFLAG(IS_CHROMEOS)
  // Only reparent if the tab_strip_region_view_ is parented to browser_view.
  top_container()->AddChildViewAt(horizontal_tab_strip_region_view_.get(), 0);
#endif  // BUILDFLAG(IS_CHROMEOS)

  if (web_app_frame_toolbar_ &&
      web_app_frame_toolbar_->parent() != top_container()) {
    top_container()->AddChildView(web_app_frame_toolbar_);
  }
  if (web_app_window_title_ &&
      web_app_window_title_->parent() != top_container()) {
    top_container()->AddChildView(web_app_window_title_);
  }
}

void BrowserView::ReparentTabStripAndWebAppViewsToBrowserView(
    TabStripAndWebAppViewsReparentedState mode) {
  // If nothing has moved off browser_view as a parent, no need to do any work.
  if (tab_strip_web_apps_reparented_state_.empty()) {
    return;
  }

  // Remove this mode and only continue if reparented state is empty, meaning
  // all states requiring the reparenting have been exited.
  tab_strip_web_apps_reparented_state_.Remove(mode);
  if (!tab_strip_web_apps_reparented_state_.empty()) {
    return;
  }

  // The TabStrip must be placed in the same position before the reparenting
  // to maintain the correct Z-order to ensure it can receive mouse events.
  // See crbug.com/454852658.
  CHECK(horizontal_tab_strip_region_insertion_index_,
        base::NotFatalUntil::M162);
  AddChildViewAt(horizontal_tab_strip_region_view_.get(),
                 horizontal_tab_strip_region_insertion_index_.value());

  // Reparent PWA views that were moved for immersive and ChromeOS tablet
  // mode.
  if (web_app_frame_toolbar_ && web_app_frame_toolbar_->parent() != this) {
    AddChildView(web_app_frame_toolbar_.get());
  }
  if (web_app_window_title_ && web_app_window_title_->parent() != this) {
    AddChildView(web_app_window_title_.get());
  }
}

void BrowserView::EnsureFocusOrder() {
  // We want the infobar to come before the content pane, but after the bookmark
  // bar (if present) or top container (i.e. toolbar, again if present).
  if (bookmark_bar_view_ && bookmark_bar_view_->parent() == this) {
    infobar_container_->InsertAfterInFocusList(bookmark_bar_view_.get());
  } else if (top_container_->parent() == this) {
    infobar_container_->InsertAfterInFocusList(top_container_);
  }

#if DCHECK_IS_ON()
  // Make sure we didn't create any cycles in the focus order.
  CheckFocusListForCycles(top_container_);
#endif
}

bool BrowserView::CanChangeWindowIcon() const {
  // The logic of this function needs to be same as GetWindowIcon().
  if (browser_->GetType() == BrowserWindowInterface::Type::TYPE_DEVTOOLS) {
    return false;
  }
  if (web_app::AppBrowserController::From(browser_)) {
    return true;
  }
#if BUILDFLAG(IS_CHROMEOS)
  // On ChromeOS, the tabbed browser always use a static image for the window
  // icon. See GetWindowIcon().
  if (browser_->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL) {
    return false;
  }
#endif
  return true;
}

views::View* BrowserView::GetInitiallyFocusedView() {
  return nullptr;
}

bool BrowserView::ShouldShowWindowTitle() const {
  return WindowFeatureController::From(browser_)->SupportsWindowFeature(
      WindowFeatureController::WindowFeature::kFeatureTitleBar);
}

bool BrowserView::ShouldShowWindowIcon() const {
#if !BUILDFLAG(IS_CHROMEOS)
  if (GetIsWebAppType() && !GetSupportsTabStrip()) {
    return true;
  }
#endif
  return WidgetDelegate::ShouldShowWindowIcon();
}

ui::ImageModel BrowserView::GetWindowAppIcon() {
  web_app::AppBrowserController* app_controller =
      web_app::AppBrowserController::From(browser());
  return app_controller ? app_controller->GetWindowAppIcon() : GetWindowIcon();
}

ui::ImageModel BrowserView::GetWindowIcon() {
  // Use the default icon for devtools.
  if (browser_->GetType() == BrowserWindowInterface::Type::TYPE_DEVTOOLS) {
    return ui::ImageModel();
  }

  // Hosted apps always show their app icon.
  web_app::AppBrowserController* app_controller =
      web_app::AppBrowserController::From(browser());
  if (app_controller) {
    return app_controller->GetWindowIcon();
  }

#if BUILDFLAG(IS_CHROMEOS)
  ui::ResourceBundle& rb = ui::ResourceBundle::GetSharedInstance();
  if (browser_->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL) {
    return ui::ImageModel::FromImage(rb.GetImageNamed(IDR_CHROME_APP_ICON_192));
  }
  auto* window = GetNativeWindow();
  int override_window_icon_resource_id =
      window ? window->GetProperty(ash::kOverrideWindowIconResourceIdKey) : -1;
  if (override_window_icon_resource_id >= 0) {
    return ui::ImageModel::FromImage(
        rb.GetImageNamed(override_window_icon_resource_id));
  }
#endif

  if (browser_->GetType() != BrowserWindowInterface::Type::TYPE_NORMAL) {
    return ui::ImageModel::FromImage(
        WindowMetadataController::From(browser_.get())->GetCurrentPageIcon());
  }

  return ui::ImageModel();
}

bool BrowserView::ExecuteWindowsCommand(int command_id) {
  // Translate WM_APPCOMMAND command ids into a command id that the browser
  // knows how to handle.
  int command_id_from_app_command = GetCommandIDForAppCommandID(command_id);
  if (command_id_from_app_command != -1) {
    command_id = command_id_from_app_command;
  }

  // Because Windows does not go through the SystemMenuModelDelegate's
  // ExecuteCommand, we intercept the execution here.
  if (command_id == IDC_TOGGLE_VERTICAL_TABS) {
    auto* controller = tabs::VerticalTabStripStateController::From(browser_);
    if (controller) {
      // State is flipped because controller has not been updated yet.
      const bool is_vertical = !controller->ShouldDisplayVerticalTabs();
      tabs::RecordVerticalTabStripModeChanged(
          is_vertical, tabs::VerticalTabStripEntryPoint::kSystemContextMenu);
    }
  }

  return chrome::ExecuteCommand(browser_.get(), command_id);
}

std::string BrowserView::GetWindowName() const {
  return chrome::GetWindowName(browser_.get());
}

bool BrowserView::ShouldSaveWindowPlacement() const {
  // If IsFullscreen() is true, we've just changed into fullscreen mode, and
  // we're catching the going-into-fullscreen sizing and positioning calls,
  // which we want to ignore.
  return !IsFullscreen() && browser_widget_->ShouldSaveWindowPlacement() &&
         chrome::ShouldSaveWindowPlacement(browser_.get());
}

void BrowserView::SaveWindowPlacement(const gfx::Rect& bounds,
                                      ui::mojom::WindowShowState show_state) {
  CHECK(ShouldSaveWindowPlacement(), base::NotFatalUntil::M162);

  WidgetDelegate::SaveWindowPlacement(bounds, show_state);
  gfx::Rect saved_bounds = bounds;
  if (chrome::SavedBoundsAreContentBounds(browser_.get())) {
    // Invert the transformation done in GetSavedWindowPlacement().
    gfx::Size client_size = GetFrameView()->GetBoundsForClientView().size();
    if (IsToolbarVisible()) {
      client_size.Enlarge(0, -toolbar_->GetPreferredSize().height());
    }
    saved_bounds.set_size(client_size);
  }
  chrome::SaveWindowPlacement(browser_.get(), saved_bounds, show_state);
}

bool BrowserView::GetSavedWindowPlacement(
    const views::Widget* widget,
    gfx::Rect* bounds,
    ui::mojom::WindowShowState* show_state) const {
  chrome::GetSavedWindowBoundsAndShowState(browser_.get(), bounds, show_state);
  // TODO(crbug.com/40092782): Generalize this code for app and non-app popups?
  if (chrome::SavedBoundsAreContentBounds(browser_.get()) &&
      browser_->GetType() == BrowserWindowInterface::Type::TYPE_POPUP) {
    // This is normal non-app popup window. The value passed in |bounds|
    // represents two pieces of information:
    // - the position of the window, in screen coordinates (outer position).
    // - the size of the content area (inner size).
    // We need to use these values to determine the appropriate size and
    // position of the resulting window.
    if (IsToolbarVisible()) {
      // If we're showing the toolbar, we need to adjust |*bounds| to include
      // its desired height, since the toolbar is considered part of the
      // window's client area as far as GetWindowBoundsForClientBounds is
      // concerned...
      bounds->set_height(bounds->height() +
                         toolbar_->GetPreferredSize().height());
    }

    gfx::Rect rect =
        browser_widget_->non_client_view()->GetWindowBoundsForClientBounds(
            *bounds);
    rect.set_origin(bounds->origin());

    // Set a default popup origin if the x/y coordinates are 0 and the original
    // values were not known to be explicitly specified via window.open() in JS.
    if (rect.origin().IsOrigin() &&
        BrowserInitState::From(&*browser_)
                ->create_params()
                .initial_origin_specified !=
            BrowserWindowCreateParams::ValueSpecified::kSpecified) {
      rect.set_origin(WindowSizer::GetDefaultPopupOrigin(rect.size()));
    }

    // Constrain the final bounds to the target screen's available area. Bounds
    // enforcement applied earlier does not know the specific frame dimensions,
    // but generally yields bounds on the appropriate screen.
    auto display = display::Screen::Get()->GetDisplayMatching(rect);
    rect.AdjustToFit(display.work_area());

    *bounds = rect;
    *show_state = ui::mojom::WindowShowState::kNormal;
  }

  // We return true because we can _always_ locate reasonable bounds using the
  // WindowSizer, and we don't want to trigger the Window's built-in "size to
  // default" handling because the browser window has no default preferred size.
  return true;
}

views::View* BrowserView::GetContentsView() {
  return multi_contents_view_->GetActiveContentsView();
}

views::ClientView* BrowserView::CreateClientView(views::Widget* widget) {
  return this;
}

std::unique_ptr<views::View> BrowserView::CreateOverlayView() {
  auto overlay_view =
      std::make_unique<TopContainerOverlayView>(weak_ptr_factory_.GetWeakPtr());
  overlay_view_tracker_.SetView(overlay_view.get());
  overlay_view->SetVisible(false);
  overlay_view->SetEventTargeter(std::make_unique<views::ViewTargeter>(
      std::make_unique<OverlayViewTargeterDelegate>()));
  return overlay_view;
}

#if BUILDFLAG(IS_MAC)
views::View* BrowserView::CreateMacOverlayView() {
  CHECK(WindowFeatureController::From(browser())->UsesImmersiveFullscreenMode(),
        base::NotFatalUntil::M162);

  // Create the toolbar overlay widget.
  overlay_widget_ = OverlayWidgetMac::Create(this, GetWidget());

  // Create a new TopContainerOverlayView. The tab strip, omnibox, bookmarks
  // etc. will be contained within this view. Right clicking on the blank space
  // that is not taken up by the child views should show the context menu. Set
  // the BrowserWidget as the context menu controller to handle displaying the
  // top container context menu.
  std::unique_ptr<TopContainerOverlayView> overlay_view =
      std::make_unique<TopContainerOverlayView>(weak_ptr_factory_.GetWeakPtr());
  overlay_view->set_context_menu_controller(browser_widget());

  overlay_view->SetEventTargeter(std::make_unique<views::ViewTargeter>(
      std::make_unique<OverlayViewTargeterDelegate>()));
  overlay_view_tracker_.SetView(overlay_view.get());
  // crbug.com/457473745: Set the overlay view as the widget's contents view
  // to ensure it's sized to the widget. This prevents the overlay from having
  // empty bounds during layout, which might hide its children.
  overlay_widget_->SetContentsView(std::move(overlay_view));

  if (WindowFeatureController::From(browser())
          ->UsesImmersiveFullscreenTabbedMode()) {
    // Create the tab overlay widget as a child of overlay_widget_.
    tab_overlay_widget_ = OverlayWidgetMac::Create(this, overlay_widget_.get());
    auto tab_overlay_view = std::make_unique<TabContainerOverlayViewMac>(
        weak_ptr_factory_.GetWeakPtr());
    tab_overlay_view->set_context_menu_controller(browser_widget());
    tab_overlay_view->SetEventTargeter(std::make_unique<views::ViewTargeter>(
        std::make_unique<OverlayViewTargeterDelegate>()));
    tab_overlay_view_ = tab_overlay_view.get();
    tab_overlay_widget_->SetContentsView(std::move(tab_overlay_view));
  }

  return overlay_view_tracker_.view();
}
#endif  // IS_MAC

void BrowserView::OnWidgetDestroying(views::Widget* widget) {
  CHECK(widget_observation_.IsObservingSource(widget),
        base::NotFatalUntil::M162);
  widget_observation_.Reset();

  left_loom_input_.reset();

  // Permanently suppress layout during teardown to avoid running layout on
  // destroying child views or widgets.
  suppress_layout_for_teardown_ = true;

  // Destroy any remaining WebContents early on. Doing so may result in
  // calling back to one of the Views/LayoutManagers or supporting classes of
  // BrowserView. By destroying here we ensure all said classes are valid.
  // Note: The BrowserViewTest tests rely on the contents being destroyed in the
  // order that they were present in the tab strip.
  while (browser()->GetTabStripModel()->count()) {
    browser()->GetTabStripModel()->DetachAndDeleteWebContentsAt(0);
  }

  // Also destroy WebUI toolbar WebContents early so that its renderer process
  // halts script execution and does not try to query browser IPC services
  // (such as Windows DirectWrite font proxy) after teardown begins.
  if (toolbar_) {
    toolbar_->DestroyWebUIToolbarWebContents();
  }
}

void BrowserView::OnWidgetActivationChanged(views::Widget* widget,
                                            bool active) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (!active && notifiers_) {
    // A page lease must not become current again on returning to this window.
    notifiers_->InvalidatePage();
  }
#endif
#if BUILDFLAG(IS_MAC)
  if (active && browser_->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
    magican::theme::RefreshPrincipalTheme(*browser_->GetProfile());
  }
  if (active && toolbar_ && toolbar_->avatar_toolbar_button()) {
    toolbar_->avatar_toolbar_button()->RefreshWorkspaceIdentity();
  }
#elif BUILDFLAG(IS_LINUX)
  if (active) {
    magican::theme::RefreshLinuxPrincipalLook(*browser_);
  }
#endif
  if (!active && left_loom_input_) {
    left_loom_input_->Dismiss(/*restore_focus=*/false);
  }
  if (browser_->GetWindow()) {
    if (active) {
      if (restore_focus_on_activation_.has_value() &&
          restore_focus_on_activation_.value()) {
        restore_focus_on_activation_ = false;

        // Set initial focus change on the first activation if there is no
        // modal dialog.
        if (!WidgetHasChildModalDialog(GetWidget())) {
          RestoreFocus();
        }
      }
    }
  }

  ExtensionKeybindingRegistryViews::From(browser_)->OnHostActivationChanged(
      active);
  if (active) {
    MaybeHandoffStandaloneLoom();
  }
}

void BrowserView::OnWidgetBoundsChanged(views::Widget* widget,
                                        const gfx::Rect& new_bounds) {
  if (left_loom_input_ && left_loom_coordinator_->IsLoomPeeking() &&
      new_bounds.size() != last_widget_bounds_.size()) {
    left_loom_input_->Dismiss(/*restore_focus=*/false);
  }
  TryNotifyWindowBoundsChanged(new_bounds);
}

void BrowserView::OnWindowBeginUserBoundsChange() {
  if (interactive_resize_in_progress_) {
    return;
  }
  WebContents* web_contents = GetActiveWebContents();
  if (!web_contents) {
    return;
  }
  interactive_resize_in_progress_ = true;
}

void BrowserView::OnWindowEndUserBoundsChange() {
  interactive_resize_in_progress_ = false;
  TryNotifyWindowBoundsChanged(GetWidget()->GetWindowBoundsInScreen());
}

void BrowserView::OnWidgetMove() {
  if (!initialized_) {
    // Creating the widget can trigger a move. Ignore it until we've initialized
    // things.
    return;
  }

  // There may be no status bubbles if this is invoked during construction.
  std::vector<StatusBubble*> status_bubbles = GetStatusBubbles();
  for (StatusBubble* status_bubble : status_bubbles) {
    static_cast<StatusBubbleViews*>(status_bubble)->Reposition();
  }

  BookmarkBubbleView::Hide();

  // Close the omnibox popup, if any.
  if (auto* popup_closer = omnibox::OmniboxPopupCloser::From(browser())) {
    popup_closer->CloseWithReason(
        omnibox::PopupCloseReason::kBrowserWidgetMoved);
  }
}

views::Widget* BrowserView::GetWidget() {
  return View::GetWidget();
}

const views::Widget* BrowserView::GetWidget() const {
  return View::GetWidget();
}

void BrowserView::CreateTabSearchBubble() {
  if (auto* tab_search_host = GetTabSearchBubbleHost()) {
    tab_search_host->ShowTabSearchBubble(true);
  }
}

void BrowserView::CloseTabSearchBubble() {
  if (auto* tab_search_host = GetTabSearchBubbleHost()) {
    tab_search_host->CloseTabSearchBubble();
  }
}

void BrowserView::DeleteBrowserWindow() {
  CHECK(browser_widget_);

  // Window placement is expected to be saved when the window closes.
  // Determination for whether placement should be saved depends on the
  // BrowserWidget object. `SaveWindowPlacementIfNeeded()` must be called here
  // before the frame is destroyed to mitigate UAF risk.
  browser_widget_->SaveWindowPlacementIfNeeded();

  browser_widget_.reset();
  // BrowserWidget owns BrowserView in its views::View hierarchy and `this` will
  // not be valid after this returns.
}

void BrowserView::SetForceShowBookmarkBarFlag(
    BookmarkBarController::ForceShowFlag flag) {
  BookmarkBarController::From(browser_.get())
      ->SetForceShowBookmarkBarFlag(flag);
}

void BrowserView::ClearForceShowBookmarkBarFlag(
    BookmarkBarController::ForceShowFlag flag) {
  BookmarkBarController::From(browser_.get())
      ->ClearForceShowBookmarkBarFlag(flag);
}

BookmarkBar::State BrowserView::bookmark_bar_state() const {
  return BookmarkBarController::From(browser_.get())->bookmark_bar_state();
}

void BrowserView::UpdateTabSearchBubbleHost() {
  if (!GetIsNormalType() || organizer_panel::IsOrganizerPanelFeatureEnabled()) {
    return;
  }

  auto* vertical_tab_strip_state_controller =
      tabs::VerticalTabStripStateController::From(browser_);
  if (vertical_tab_strip_state_controller &&
      vertical_tab_strip_state_controller->ShouldDisplayVerticalTabs()) {
    auto* combo_button =
        vertical_tab_strip_region_view_->GetTopContainer()->GetComboButton();
    tab_search_bubble_host_ = std::make_unique<TabSearchBubbleHost>(
        combo_button->end_button(), browser_.get());
    combo_button->SetTabSearchBubbleHost(tab_search_bubble_host_.get());
  } else {
    auto* combo_button =
        BrowserElementsViews::From(browser_.get())
            ->GetViewAs<TabStripComboButton>(kTabStripComboButtonElementId);
    tab_search_bubble_host_ = std::make_unique<TabSearchBubbleHost>(
        combo_button->end_button(), browser_.get());
    combo_button->SetTabSearchBubbleHost(tab_search_bubble_host_.get());
  }
}

void BrowserView::ShowSplitView(bool focus_active_view) {
  const int active_index = browser_->GetTabStripModel()->active_index();

  std::optional<split_tabs::SplitTabId> split_tab_id =
      browser_->GetTabStripModel()->GetTabAtIndex(active_index)->GetSplit();

  CHECK(split_tab_id.has_value());
  split_tabs::SplitTabData* split_data =
      browser_->GetTabStripModel()->GetSplitData(split_tab_id.value());

  std::vector<tabs::TabInterface*> split_tabs = split_data->ListTabs();

  for (size_t i = 0; tabs::TabInterface* tab : split_tabs) {
    multi_contents_view_->SetWebContentsAtIndex(tab->GetContents(), i++);
  }
  const int first_split_tab_index =
      browser_->GetTabStripModel()->GetIndexOfTab(split_tabs[0]);
  const int relative_active_position = active_index - first_split_tab_index;
  multi_contents_view_->SetActiveIndex(relative_active_position);

  multi_contents_view_->UpdateSplitVisualData(*split_data->visual_data());

  // Set focus to the active contents avoid reentrency when setting the web
  // contents within MultiContentsView. See crbug.com/458189541 and
  // crbug.com/447369458
  if (focus_active_view) {
    if (!GetWidget()->IsActive()) {
      GetFocusManager()->SetStoredFocusView(
          multi_contents_view_->GetActiveContentsView());
      restore_focus_on_activation_ = true;
    } else {
      multi_contents_view_->GetActiveContentsView()->RequestFocus();
    }
  }
}

void BrowserView::HideSplitView() {
  multi_contents_view_->CloseSplitView();
}

void BrowserView::UpdateActiveTabInSplitView() {
  CHECK(multi_contents_view_->IsInSplitView());
  const int active_index = browser_->GetTabStripModel()->active_index();

  std::optional<split_tabs::SplitTabId> split_tab_id =
      browser_->GetTabStripModel()->GetTabAtIndex(active_index)->GetSplit();

  CHECK(split_tab_id.has_value());

  tabs::TabInterface* first_tab = browser_->GetTabStripModel()
                                      ->GetSplitData(split_tab_id.value())
                                      ->ListTabs()[0];
  const int first_split_tab_index =
      browser_->GetTabStripModel()->GetIndexOfTab(first_tab);
  const int relative_active_position = active_index - first_split_tab_index;
  multi_contents_view_->SetActiveIndex(relative_active_position);

  // When active tab changes inside a split, it's generally due to focus change.
  // However, there are cases where inactive tab can be activated without a
  // focus change e.g. using tab shortcuts and in these cases update focus.
  if (GetWidget()->IsActive() &&
      multi_contents_view_->GetInactiveContentsView()->HasFocus()) {
    multi_contents_view_->GetActiveContentsView()->RequestFocus();
  }
}

bool BrowserView::IsTabChangeInSplitView(content::WebContents* old_contents,
                                         content::WebContents* new_contents) {
  return multi_contents_view_->IsInSplitView() &&
         multi_contents_view_->GetActiveContentsView()->web_contents() ==
             old_contents &&
         multi_contents_view_->GetInactiveContentsView()->web_contents() ==
             new_contents;
}

void BrowserView::UpdateTabModalDialogHost() {
  multi_contents_view_->ExecuteOnEachVisibleContentsView(
      base::BindRepeating([](ContentsWebView* contents_view) {
        SafeInvoke(contents_view->web_contents())
            .Then(Overload<content::WebContents*>(
                &tabs::TabInterface::GetFromContents))
            .Then(Overload<>(&tabs::TabInterface::GetTabFeatures))
            .Then(&tabs::TabFeatures::tab_dialog_manager)
            .Then(&tabs::TabDialogManager::UpdateModalDialogHost);
      }));
}

void BrowserView::MaybeUpdateStoredFocusForWebContents(
    content::WebContents* web_contents) {
  ChromeWebContentsViewFocusHelper* focus_helper =
      ChromeWebContentsViewFocusHelper::FromWebContents(web_contents);
  if (!focus_helper) {
    return;
  }

  views::View* stored_focus = focus_helper->GetStoredFocus();
  if (!stored_focus) {
    return;
  }

  ContentsContainerView* container = GetActiveContentsContainerView();

  const MultiContentsView::FocusableViewMap* view_map =
      multi_contents_view_->GetFocusableViewsMapFor(container);

  // In the case that the last focused view of the WebContents is a
  // focusable in the content container view, but not corresponding to the right
  // webcontents itself, we must reset the stored focus to prevent incorrect tab
  // activation behavior when the split view is swapped in during a tab switch.
  auto it = view_map->find(stored_focus->GetClassName());
  if (it != view_map->end()) {
    views::View* current_instance = it->second;
    if (stored_focus != current_instance) {
      focus_helper->SetStoredFocusView(current_instance);
    }
  }
}

std::vector<ContentsWebView*> BrowserView::GetAllVisibleContentsWebViews() {
  std::vector<ContentsWebView*> contents_views;
  contents_views.push_back(multi_contents_view_->GetActiveContentsView());
  ContentsWebView* inactive_contents_view =
      multi_contents_view_->GetInactiveContentsView();
  if (multi_contents_view_->IsInSplitView()) {
    contents_views.push_back(inactive_contents_view);
  }
  return contents_views;
}

void BrowserView::RevealTopContainerIfNeeded() {
  auto* const immersive_mode_controller =
      ImmersiveModeController::From(browser());
  if (!immersive_mode_controller->IsEnabled()) {
    return;
  }

  // With vertical tab strip, the tab strip isn't in the immersive bar so it
  // only needs to be shown if the toolbar or location bar had focus.
  if (auto* vertical_tab_strip_state_controller =
          tabs::VerticalTabStripStateController::From(browser());
      vertical_tab_strip_state_controller &&
      vertical_tab_strip_state_controller->ShouldDisplayVerticalTabs()) {
    return;
  }

  std::unique_ptr<ImmersiveRevealedLock> revealer =
      immersive_mode_controller->GetRevealedLock(
          ImmersiveModeController::ANIMATE_REVEAL_YES);
  constexpr auto kDefaultDelay = base::Seconds(1);
  constexpr auto kZeroDelay = base::Seconds(0);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::DoNothingWithBoundArgs(std::move(revealer)),
      g_disable_revealer_delay_for_testing ? kZeroDelay : kDefaultDelay);
}

void BrowserView::GetAccessiblePanes(std::vector<views::View*>* panes) {
  // This should be in the order of pane traversal of the panes using F6
  // (Windows) or Ctrl+Back/Forward (Chrome OS).  If one of these is
  // invisible or has no focusable children, it will be automatically
  // skipped.
  // If activity indicators or a permission request chip is visible, it must be
  // in the first position in the pane traversal order to be easily accessible
  // for keyboard users.
  if (toolbar_ && toolbar_->location_bar_view() &&
      toolbar_->location_bar_view()->permission_dashboard_view() &&
      toolbar_->location_bar_view()
          ->permission_dashboard_view()
          ->GetVisible()) {
    panes->push_back(
        toolbar_->location_bar_view()->permission_dashboard_view());
  }

  panes->push_back(
      ToolbarButtonProvider::From(browser_)->GetAsAccessiblePaneView());
  if (horizontal_tab_strip_region_view_) {
    panes->push_back(horizontal_tab_strip_region_view_);
  }
  if (vertical_tab_strip_region_view_) {
    panes->push_back(vertical_tab_strip_region_view_);
  }
  if (toolbar_ && toolbar_->custom_tab_bar()) {
    panes->push_back(toolbar_->custom_tab_bar());
  }
  if (bookmark_bar_view_.get()) {
    panes->push_back(bookmark_bar_view_.get());
  }
  if (left_loom_rail_) {
    panes->push_back(left_loom_rail_);
  }
  if (infobar_container_) {
    panes->push_back(infobar_container_);
  }
  if (side_panel_) {
    panes->push_back(side_panel_);
  }
  for (views::View* pane : multi_contents_view_->GetAccessiblePanes()) {
    panes->push_back(pane);
  }
}

bool BrowserView::ShouldDescendIntoChildForEventHandling(
    gfx::NativeView child,
    const gfx::Point& location) {
  // Window for PWAs with window-controls-overlay display override should claim
  // mouse events that fall within the draggable region.
  web_app::AppBrowserController* controller =
      web_app::AppBrowserController::From(browser());
  if (AreDraggableRegionsEnabled() && controller &&
      controller->draggable_region().has_value()) {
    gfx::Point point_in_browser_view_coords(location);
    views::View::ConvertPointToTarget(GetWidget()->GetRootView(), this,
                                      &point_in_browser_view_coords);

    // Draggable regions are defined relative to the web contents.
    gfx::Point point_in_contents_web_view_coords(location);
    views::View::ConvertPointToTarget(GetWidget()->GetRootView(),
                                      GetActiveContentsWebView(),
                                      &point_in_contents_web_view_coords);

    // Draggable regions should be ignored for clicks into any browser view's
    // owned widgets, for example alerts, permission prompts or find bar.
    return !controller->draggable_region()->contains(
               point_in_contents_web_view_coords.x(),
               point_in_contents_web_view_coords.y()) ||
           WidgetOwnedByAnchorContainsPoint(point_in_browser_view_coords);
  }

  if (organizer_tray_ && organizer_tray_->GetVisible()) {
    const gfx::Point point_in_tray_coords = views::View::ConvertPointToTarget(
        GetWidget()->GetRootView(), organizer_tray_, location);
    if (organizer_tray_->HitTestPoint(point_in_tray_coords) &&
        organizer_tray_->IsPositionInWindowCaption(point_in_tray_coords)) {
      return false;
    }
  }

  return true;
}

bool BrowserView::RotatePaneFocusFromView(views::View* focused_view,
                                          bool forward,
                                          bool enable_wrapping) {
  // If an inactive bubble is showing this intentionally focuses that dialog to
  // provide an easy access method to these dialogs without requiring additional
  // keyboard shortcuts or commands. To get back out to pane cycling the dialog
  // needs to be accepted or dismissed.
  if (BrowserFocusController::From(browser())
          ->ActivateFirstInactiveBubbleForAccessibility()) {
    // We only want to signal that we have performed a rotation once for an
    // accessibility bubble. This is important for ChromeOS because the result
    // of this operation is used to determine whether or not we should rotate
    // focus out of the browser.
    // |enable_wrapping| is overloaded with the start of a rotation. Therefore,
    // we can use it to ensure that we only return that we have rotated once to
    // the caller.
    // TODO(crbug.com/40274273): the overloaded |enable_wrapping| is not
    // intuitive and confusing. Refactor this so that start of rotation is more
    // clear and not mangled up with wrapping.
    return enable_wrapping;
  }

  return views::WidgetDelegate::RotatePaneFocusFromView(focused_view, forward,
                                                        enable_wrapping);
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, views::ClientView overrides:

views::CloseRequestResult BrowserView::OnWindowCloseRequested() {
  // You cannot close a frame for which there is an active originating drag
  // session.
  if (tab_strip_view() && !tab_strip_view()->IsTabStripCloseable()) {
    return views::CloseRequestResult::kCannotClose;
  }

  // Give beforeunload handlers, the user, or policy the chance to cancel the
  // close before we hide the window below.
  if (!UnloadController::From(browser_)->HandleBeforeClose()) {
    return views::CloseRequestResult::kCannotClose;
  }

  views::CloseRequestResult result = views::CloseRequestResult::kCanClose;
  if (!browser_->GetTabStripModel()->empty()) {
    // Tab strip isn't empty.  Hide the frame (so it appears to have closed
    // immediately) and close all the tabs, allowing the renderers to shut
    // down. When the tab strip is empty we'll be called back again.
    browser_widget_->Hide();
    result = views::CloseRequestResult::kCannotClose;
  }

  // Layout must be suppressed during teardown permanently once window closing
  // has started to prevent any subsequent layout passes while tabs and child
  // views are torn down.
  suppress_layout_for_teardown_ = true;

  UnloadController::From(browser_)->OnWindowClosing();
  return result;
}

int BrowserView::NonClientHitTest(const gfx::Point& point) {
#if BUILDFLAG(IS_MAC)
  // The top container while in immersive fullscreen on macOS lives in another
  // Widget (OverlayWidgetMac). This means that BrowserView does not need to
  // consult BrowserViewLayout::NonClientHitTest() to calculate the hit test.
  //
  // Note that this can occasionally be hit during teardown, so check if the
  // controller still exists.
  if (auto* controller = ImmersiveModeController::From(browser());
      controller && controller->IsEnabled()) {
    // Handle hits on the overlay widget when it is hovering overtop of the
    // content view.
    gfx::Point screen_point(point);
    View::ConvertPointToScreen(this, &screen_point);
    if (tab_overlay_widget() && tab_overlay_widget()->IsVisible() &&
        tab_overlay_widget()->GetWindowBoundsInScreen().Contains(
            screen_point)) {
      return HTCAPTION;
    } else if (overlay_widget() && overlay_widget()->IsVisible() &&
               overlay_widget()->GetWindowBoundsInScreen().Contains(
                   screen_point)) {
      return HTCLIENT;
    }

    // The vertical tabstrip and organizer tray are not part of the overlay in
    // immersive mode and must be tested separately.
    if (vertical_tab_strip_region_view_ &&
        vertical_tab_strip_region_view_->GetVisible()) {
      gfx::Point test_point(point);
      if (ConvertedHitTest(parent(), vertical_tab_strip_region_view_,
                           &test_point)) {
        if (vertical_tab_strip_region_view_->IsPositionInWindowCaption(
                test_point)) {
          return HTCAPTION;
        }
        return HTCLIENT;
      }
    }

    if (organizer_tray_ && organizer_tray_->GetVisible()) {
      gfx::Point test_point(point);
      if (ConvertedHitTest(parent(), organizer_tray_, &test_point)) {
        if (organizer_tray_->IsPositionInWindowCaption(test_point)) {
          return HTCAPTION;
        }
        return HTCLIENT;
      }
    }

    return views::ClientView::NonClientHitTest(point);
  }
#endif  // BUILDFLAG(IS_MAC)

  // Since the TabStrip only renders in some parts of the top of the window,
  // the un-obscured area is considered to be part of the non-client caption
  // area of the window. So we need to treat hit-tests in these regions as
  // hit-tests of the titlebar.
  gfx::Point point_in_browser_view_coords(point);
  views::View::ConvertPointToTarget(parent(), this,
                                    &point_in_browser_view_coords);

  // Check if the point is in the web_app_frame_toolbar_. Because this toolbar
  // can entirely be within the window controls overlay area, this check needs
  // to be done before the window controls overlay area check below.
  if (web_app_frame_toolbar_) {
    int web_app_component =
        views::GetHitTestComponent(web_app_frame_toolbar_, point);
    if (web_app_component != HTNOWHERE) {
      return web_app_component;
    }
  }

  // Let the frame handle any events that fall within the bounds of the window
  // controls overlay.
  if (IsWindowControlsOverlayEnabled() && GetActiveWebContents()) {
    // The window controls overlays are to the left and/or right of the
    // |titlebar_area_rect|.
    gfx::Rect titlebar_area_rect =
        GetActiveWebContents()->GetWindowsControlsOverlayRect();

    // The top area rect is the same height as the |titlebar_area_rect| but
    // fills the full width of the browser view.
    gfx::Rect top_area_rect(0, titlebar_area_rect.y(), width(),
                            titlebar_area_rect.height());

    // If the point is within the top_area_rect but not the titlebar_area_rect,
    // then it must be in the window controls overlay.
    if (top_area_rect.Contains(point_in_browser_view_coords) &&
        !titlebar_area_rect.Contains(point_in_browser_view_coords)) {
      return HTNOWHERE;
    }
  }

  // See if the mouse pointer is within the bounds of the
  // OrganizerPanelView.
  if (organizer_tray_ && organizer_tray_->GetVisible()) {
    gfx::Point test_point(point);
    if (ConvertedHitTest(parent(), organizer_tray_, &test_point)) {
      if (organizer_tray_->IsPositionInWindowCaption(test_point)) {
        return HTCAPTION;
      }
      return HTCLIENT;
    }
  }

  if (vertical_tab_strip_region_view_ &&
      vertical_tab_strip_region_view_->GetVisible()) {
    // See if the mouse pointer is within the bounds of the
    // VerticalTabStripRegionView.
    gfx::Point test_point(point);
    if (ConvertedHitTest(parent(), vertical_tab_strip_region_view_,
                         &test_point)) {
      if (vertical_tab_strip_region_view_->IsPositionInWindowCaption(
              test_point)) {
        // We return HTNOWHERE so that the caller will hit-test the window
        // controls before finally falling back to HTCAPTION.
        return HTNOWHERE;
      }
      return HTCLIENT;
    } else {
      gfx::Point test_point2(point);
      if (ConvertedHitTest(parent(), top_container_, &test_point2) &&
          top_container_->IsPositionInWindowCaption(test_point2)) {
        // We return HTNOWHERE so that the caller will hit-test the window
        // controls before finally falling back to HTCAPTION.
        return HTNOWHERE;
      }
    }
  } else if (GetTabStripVisible()) {
    // Determine if the Horizontal TabStrip exists and is capable of being
    // clicked on. We might be a popup window without a TabStrip. Use
    // `GetTabStripVisible` as the tabstrip might have been hidden in immersive
    // mode.

    // See if the mouse pointer is within the bounds of the
    // HorizontalTabStripRegionView.
    gfx::Point test_point(point);
    if (ConvertedHitTest(parent(), horizontal_tab_strip_region_view_,
                         &test_point)) {
      if (horizontal_tab_strip_region_view_->IsPositionInWindowCaption(
              test_point)) {
        return HTCAPTION;
      }
      return HTCLIENT;
    }

    // The top few pixels of the TabStrip are a drop-shadow - as we're pretty
    // starved of draggable area, let's give it to window dragging (this also
    // makes sense visually).
    // TODO(tluk): Investigate the impact removing this has on draggable area
    // given the tab strip no longer uses shadows.
    views::Widget* widget = GetWidget();
    if (!(widget->IsMaximized() || widget->IsFullscreen()) &&
        (point_in_browser_view_coords.y() <
         (horizontal_tab_strip_region_view_->y() + kTabShadowSize))) {
      // We return HTNOWHERE as this is a signal to our containing
      // NonClientView that it should figure out what the correct hit-test
      // code is given the mouse position...
      return HTNOWHERE;
    }
  }

  // For apps with window-controls-overlay or unframed display mode, see if
  // we're in an app defined draggable region so we can return `HTCAPTION`.
  web_app::AppBrowserController* controller =
      web_app::AppBrowserController::From(browser());

  if (AreDraggableRegionsEnabled() && controller &&
      controller->draggable_region().has_value()) {
    // Draggable regions are defined relative to the web contents.
    gfx::Point point_in_contents_web_view_coords(point_in_browser_view_coords);
    views::View::ConvertPointToTarget(this, GetContentsView(),
                                      &point_in_contents_web_view_coords);

    if (controller->draggable_region()->contains(
            point_in_contents_web_view_coords.x(),
            point_in_contents_web_view_coords.y())) {
      // Draggable regions should be ignored for clicks into any browser view's
      // owned widgets, for example alerts, permission prompts or find bar.
      return WidgetOwnedByAnchorContainsPoint(point_in_browser_view_coords)
                 ? HTCLIENT
                 : HTCAPTION;
    }
  }

  // If the point's y coordinate is below the top of the topmost view and
  // otherwise within the bounds of this view, the point is considered to be
  // within the client area.
  gfx::Rect bounds_from_toolbar_top = bounds();
  bounds_from_toolbar_top.Inset(gfx::Insets::TLBR(GetClientAreaTop(), 0, 0, 0));
  if (bounds_from_toolbar_top.Contains(point)) {
    return HTCLIENT;
  }

  // If the point's y coordinate is above the top of the toolbar, but not
  // over the tabstrip (per previous checking in this function), then we
  // consider it in the window caption (e.g. the area to the right of the
  // tabstrip underneath the window controls). However, note that we DO NOT
  // return HTCAPTION here, because when the window is maximized the window
  // controls will fall into this space (since the BrowserView is sized to
  // entire size of the window at that point), and the HTCAPTION value will
  // cause the window controls not to work. So we return HTNOWHERE so that the
  // caller will hit-test the window controls before finally falling back to
  // HTCAPTION.
  gfx::Rect tabstrip_background_bounds = bounds();
  gfx::Point toolbar_origin = toolbar_->origin();
  views::View::ConvertPointToTarget(top_container_, this, &toolbar_origin);
  tabstrip_background_bounds.set_height(toolbar_origin.y());
  if (tabstrip_background_bounds.Contains(point)) {
    return HTNOWHERE;
  }

  // If the point is somewhere else, delegate to the default implementation.
  return views::ClientView::NonClientHitTest(point);
}

gfx::Size BrowserView::GetMinimumSize() const {
  auto* const layout = GetBrowserViewLayout();
  return layout ? layout->GetMinimumSize(this) : gfx::Size();
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, views::View overrides:

void BrowserView::Layout(PassKey) {
  TRACE_EVENT0("ui", "BrowserView::Layout");
  // Do not perform layout if the view is not yet initialized, in fullscreen
  // transition, shutting down, or if the underlying widget has already closed.
  if (!initialized_ || in_process_fullscreen_ ||
      suppress_layout_for_teardown_ ||
      (browser_widget_ && browser_widget_->IsClosed())) {
    return;
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  UpdateComposerVisibility();
#endif
  if (base::FeatureList::IsEnabled(
          features::kDeferLayoutDuringBrowserStartup) &&
      startup_layout_state_ == StartupLayoutState::kDeferring &&
      browser_widget_ && !browser_widget_->IsVisible()) {
    // If the browser window is invisible during early startup, defer any layout
    // requests that occur after the first initial layout pass. This absorbs the
    // storm of redundant layout calculations triggered by asynchronously
    // loading components (such as the WebUI Toolbar) before they are painted.
    //
    // Note that the first initial layout pass (where state is kInitial) is NOT
    // deferred. This initial pass establishes the starting bounds for all child
    // views, including WebUIToolbarWebView (which sizes its child
    // views::WebView via FillLayout). Subsequent layouts while invisible are
    // safe to skip because the window size has not changed, meaning the initial
    // bounds remain valid.
    //
    // However, if the window size changed since the last layout pass, do not
    // defer; child views must be laid out to match the new window size.
    //
    // Also, if the active contents container has not yet received its
    // initial non-empty bounds (e.g. during tab restore or when the first tab
    // is added to the window), allow this layout pass so that the web contents
    // gets properly sized before it starts loading.
    const bool size_changed = size() != last_laid_out_size_;
    if (!size_changed && (size().IsEmpty() || !GetContentsSize().IsEmpty())) {
      layout_deferred_while_invisible_ = true;
      return;
    }
  }

  // Allow only a single layout operation once top controls sliding begins.
  if (top_controls_slide_controller_ &&
      top_controls_slide_controller_->IsEnabled() &&
      top_controls_slide_controller_->IsTopControlsSlidingInProgress()) {
    if (did_first_layout_while_top_controls_are_sliding_) {
      return;
    }
    did_first_layout_while_top_controls_are_sliding_ = true;
  } else {
    did_first_layout_while_top_controls_are_sliding_ = false;
  }

  if (left_loom_coordinator_) {
    if (IsFullscreen() && left_loom_input_ &&
        left_loom_coordinator_->IsLoomPeeking()) {
      left_loom_input_->Dismiss(/*restore_focus=*/false);
    }
    left_loom_coordinator_->SetThreadOnLeft(IsMagicanPanelOnLeft());
    UpdateLeftLoomTabCollapse();
  }
  const bool had_left_loom_rail = IsLeftLoomRailReserved();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  UpdateComposerSplitPlacement();
#endif
  LayoutSuperclass<views::View>(this);
#if BUILDFLAG(IS_MAC)
  LayoutMagicanTapeSheet();
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  LayoutComposerSplit();
  UpdateNotifiersLayout();
  UpdateComposerPageAxis();
  if (!composer_address_start_.IsEmpty()) {
    StartComposerAddressTravel();
  }
  UpdateComposerAddressTravelDestination();
#endif
  if (had_left_loom_rail != IsLeftLoomRailReserved()) {
    if (auto* bar = GetLocationBarView()) {
      // The toolbar may have laid out before the rail. Update its decorations
      // once when the reservation changes, including when its width is stable.
      bar->InvalidateLayout();
    }
  }

  // TODO(jamescook): Why was this in the middle of layout code?
  toolbar_->location_bar()->UpdateFocusBehavior(IsToolbarVisible());
  GetFrameView()->UpdateMinimumSize();

  if (omnibox::IsWebUIOmniboxInBrowserViewEnabled()) {
    // When the WebUI Omnibox is embedded directly in the `BrowserView` (instead
    // of being a separate popup widget), its layout depends on the position of
    // the `LocationBarView`. We must update its layout after the
    // `BrowserView` layout to ensure it aligns correctly with the location bar.
    SafeInvoke(toolbar_->location_bar())
        .Then(&LocationBar::GetOmniboxPopupView)
        .Then(&OmniboxPopupView::AsOmniboxPopupViewBrowserView)
        .Then(&OmniboxPopupViewBrowserView::UpdateLayout);
  }

  // Some of the situations when the BrowserView is laid out are:
  // - Enter/exit immersive fullscreen mode.
  // - Enter/exit tablet mode.
  // - At the beginning/end of the top controls slide behavior in tablet mode.
  // The above may result in a change in the location bar's position, to which a
  // permission bubble may be anchored. For that we must update its anchor
  // position.
  WebContents* contents = browser_->GetTabStripModel()->GetActiveWebContents();
  if (contents &&
      permissions::PermissionRequestManager::FromWebContents(contents)) {
    permissions::PermissionRequestManager::FromWebContents(contents)
        ->UpdateAnchor();
  }

  // Update dialog and bubble anchors.

  if (dialog_anchor_ || fallback_popup_anchor_) {
    // This needs to be enough that any bubble is visually overlapping the
    // toolbar, to keep it from rendering entirely in the contents area.
    constexpr int kAdditionalDialogToolbarOverlap = 3;
    gfx::Rect rect(GetBrowserViewLayout()
                       ->GetWebContentsModalDialogHost()
                       ->GetDialogPosition(gfx::Size()),
                   gfx::Size());
    // Move up and make its size nonzero.
    rect.Outset(gfx::Outsets::TLBR(1, 1, 0, 1));

    if (fallback_popup_anchor_) {
      fallback_popup_anchor_->MaybeUpdateAnchor(rect);
    }

    if (dialog_anchor_) {
      rect.Offset(0, -kAdditionalDialogToolbarOverlap);
      // When the dialog anchor is still within the bounds of the contents
      // container, it is hidden. This handles immersive fullscreen cases,
      // including "always show toolbar" mode on Mac, where it is not possible
      // to position the dialog safely.
      dialog_anchor_->SetHidden(
          multi_contents_view_->bounds().Contains(rect.bottom_center()));
      dialog_anchor_->MaybeUpdateAnchor(rect);
    }
  }

  if (auto* const user_education =
          UserEducationServiceFactory::GetForBrowserContext(GetProfile())) {
    user_education->help_bubble_factory_registry().NotifyAnchorBoundsChanged(
        GetElementContext());
  }

  // Mark the first layout pass as complete. This initial layout allows the
  // window to calculate its starting bounds. Subsequent layouts while the
  // window is invisible can then be safely deferred.
  if (startup_layout_state_ == StartupLayoutState::kInitial) {
    startup_layout_state_ = StartupLayoutState::kDeferring;
  }

  layout_deferred_while_invisible_ = false;
  last_laid_out_size_ = size();
}

void BrowserView::OnGestureEvent(ui::GestureEvent* event) {
  int command;
  if (GetGestureCommand(event, &command) &&
      chrome::IsCommandEnabled(browser(), command)) {
    chrome::ExecuteCommandWithDisposition(
        browser(), command, ui::DispositionFromEventFlags(event->flags()));
    return;
  }

  ClientView::OnGestureEvent(event);
}

void BrowserView::ViewHierarchyChanged(
    const views::ViewHierarchyChangedDetails& details) {
  // Override here in order to suppress the call to
  // views::ClientView::ViewHierarchyChanged();
}

void BrowserView::AddedToWidget() {
  // BrowserView may be added to a widget more than once if the user changes
  // themes after starting the browser. Do not re-initialize BrowserView in
  // this case.
  if (initialized_) {
    return;
  }

  views::ClientView::AddedToWidget();

#if BUILDFLAG(IS_WIN)
  // Register for screen capture exclusion updates. This is specific to
  // Document PiP windows, which are fully-fledged BrowserViews.
  if (GetIsPictureInPictureType() &&
      base::FeatureList::IsEnabled(features::kExcludePipFromScreenCapture)) {
    pip_exclusion_observer_ =
        std::make_unique<PipExclusionObserverImpl>(GetWidget());
    bool is_excluded =
        content::desktop_capture::IsPipExcludedFromScreenCapture();
    GetWidget()->SetExcludeFromScreenCapture(is_excluded);
  }
#endif

  widget_observation_.Observe(GetWidget());

#if BUILDFLAG(IS_MAC)
  if (browser_->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
    magican::theme::RefreshPrincipalTheme(*browser_->GetProfile());
  }
#elif BUILDFLAG(IS_LINUX)
  magican::theme::RefreshLinuxPrincipalLook(*browser_);
#endif

  auto* browser_elements =
      BrowserElements::From(browser_)->AsA<BrowserElementsViewsImpl>();
  browser_elements->Init(this);
  browser_elements->AddRetrievalCallback(
      kActiveContentsWebViewRetrievalId,
      base::BindRepeating(&BrowserView::GetActiveContentsWebView,
                          base::Unretained(this)));
  browser_elements->AddRetrievalCallback(
      kVerticalTabStripRegionRetrievalId,
      base::BindRepeating(
          [](BrowserView* browser_view) -> views::View* {
            return browser_view->vertical_tab_strip_region_view_;
          },
          base::Unretained(this)));

  // Stow a pointer to this object onto the window handle so that we can get at
  // it later when all we have is a native view.
  GetWidget()->SetNativeWindowProperty(kBrowserViewKey, this);

  // Stow a pointer to the browser's profile onto the window handle so that we
  // can get it later when all we have is a native view.
  GetWidget()->SetNativeWindowProperty(Profile::kProfileKey,
                                       browser_->GetProfile());

#if defined(USE_AURA)
  // Stow a pointer to the browser's profile onto the window handle so
  // that windows will be styled with the appropriate NativeTheme.
  SetThemeProfileForWindow(GetNativeWindow(), browser_->GetProfile());
#endif

  toolbar_->Init();
  if (GetIsNormalType() && !GetProfile()->IsOffTheRecord()) {
    toolbar_->InitWheelStrip(
        top_container_,
        base::BindRepeating(&BrowserView::CanOpenRunsNotifier,
                            base::Unretained(this)),
        base::BindRepeating(&BrowserView::OpenRunsNotifierItem,
                            weak_ptr_factory_.GetWeakPtr()));
#if BUILDFLAG(IS_MAC)
    // The capture strip's region control opens the same signed picker the
    // tray's "Screen region" item starts. WheelStripPickScreenRegion gates
    // the click the way RefreshTraySurfaceActions gates the menu item and
    // pins the row's capture custody (window, document, navigation and the
    // capture snapshot that raised the row); the supervisor re-runs that
    // authority check on the UI sequence when the queued request runs, so a
    // context that retires before the helper opens the picker refuses.
    toolbar_->SetWheelCapturePick(
        base::BindRepeating(&BrowserView::WheelStripPickScreenRegion,
                            weak_ptr_factory_.GetWeakPtr()));
#endif
  }

  if (omnibox::IsWebUIOmniboxInBrowserViewEnabled()) {
    // When the WebUI Omnibox is embedded directly in the `BrowserView` (instead
    // of being a separate popup widget), the popup view needs a reference to
    // `BrowserView` to add the popup frame as a child view. We inject it here
    // after the toolbar (and location bar) have been initialized.
    SafeInvoke(toolbar_->location_bar())
        .Then(&LocationBar::GetOmniboxPopupView)
        .Then(&OmniboxPopupView::AsOmniboxPopupViewBrowserView)
        .Then(&OmniboxPopupViewBrowserView::SetBrowserView, this);
  }

  UpdateTabSearchBubbleHost();

#if BUILDFLAG(IS_CHROMEOS)
  // TopControlsSlideController must be initialized here in AddedToWidget()
  // rather than Init() as it depends on the browser frame being ready.
  // It also needs to be after the |toolbar_| had been initialized since it uses
  // the omnibox.
  if (GetIsNormalType()) {
    CHECK(browser_widget_, base::NotFatalUntil::M162);
    CHECK(toolbar_, base::NotFatalUntil::M162);
    top_controls_slide_controller_ =
        std::make_unique<TopControlsSlideControllerChromeOS>(this);
  }
#endif

  LoadAccelerators();

  // ImmersiveModeController may depend on the presence of a Widget, so it
  // is initialized here.
  auto* const immersive_mode_controller =
      ImmersiveModeController::From(browser());
  immersive_mode_controller->Init(this);
  immersive_mode_controller->AddObserver(this);

  // WebAppFrameToolbarView depends on ImmersiveModeController so initialize it
  // here.
  if (GetIsWebAppType()) {
    web_app_frame_toolbar_ =
        AddChildView(std::make_unique<WebAppFrameToolbarView>(this));
    if (ShouldShowWindowTitle()) {
      web_app_window_title_ =
          AddChildView(std::make_unique<views::Label>(GetWindowTitle()));
      web_app_window_title_->SetID(VIEW_ID_WINDOW_TITLE);
    }
  }

#if BUILDFLAG(IS_CHROMEOS)
  // If in tablet mode, reparent web app views since they have different
  // parent requirements.
  if (ui::TouchUiController::Get()->touch_ui()) {
    ReparentTabStripAndWebAppViewsToTopContainer(
        TabStripAndWebAppViewsReparentedState::kTouchMode);
  }
#endif  // BUILDFLAG(IS_CHROMEOS)

  UpdateWindowControlsOverlayEnabled();
  UpdateUnframedModeEnabled();

  // TODO(crbug.com/40664862): Remove BrowserViewLayout dependence on
  // Widget and move to the constructor.
  BrowserViewLayoutViews layout_views;

  // LINT.IfChange(BrowserViewLayoutViews)
  layout_views.browser_view = this;
  layout_views.window_scrim = window_scrim_view_;
  layout_views.side_panel_content_transition_scrim =
      side_panel_content_transition_scrim_view_;
  layout_views.main_shadow_overlay = main_shadow_overlay_;
  layout_views.main_background_region = main_background_region_;
  layout_views.top_container = top_container_;
  layout_views.web_app_frame_toolbar = web_app_frame_toolbar_;
  layout_views.web_app_window_title = web_app_window_title_;
  layout_views.horizontal_tab_strip_region_view =
      horizontal_tab_strip_region_view_;
  layout_views.left_loom_rail = left_loom_rail_;
  layout_views.left_loom_resize = left_loom_resize_;
  layout_views.left_loom_move_panel = left_loom_move_panel_;
  // Post-layout records the applied rail reservation on this coordinator.
  layout_views.left_loom_coordinator = left_loom_coordinator_.get();
  layout_views.vertical_tab_strip_region_view = vertical_tab_strip_region_view_;
  layout_views.vertical_tab_strip_background_blur_backdrop =
      vertical_tab_strip_background_blur_backdrop_;
  layout_views.vertical_tab_strip_bottom_corner =
      vertical_tab_strip_bottom_corner_;
  layout_views.vertical_tab_strip_top_corner = vertical_tab_strip_top_corner_;
  layout_views.organizer_tray = organizer_tray_;
  layout_views.toolbar = toolbar_;
  layout_views.status_strips = toolbar_->wheel_strip_view();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  layout_views.composer = composer_floor_slot_;
  layout_views.composer_at_top =
      GetProfile()->GetPrefs()->GetBoolean(prefs::kMagicanComposerAtTop);
#endif
  layout_views.infobar_container = infobar_container_;
  layout_views.multi_contents_view = multi_contents_view_;
  layout_views.side_panel = side_panel_;
  layout_views.top_container_separator = top_container_separator_;
  // LINT.ThenChange(//chrome/browser/ui/views/frame/layout/browser_view_layout.h:BrowserViewLayoutViews)

  SetLayoutManager(BrowserViewLayout::CreateLayout(
      std::make_unique<BrowserViewLayoutDelegateImpl>(*this), browser(),
      std::move(layout_views)));

  EnsureFocusOrder();

  // At this point a ToolbarButtonProvider must have been set. It is set only
  // once per browser instance.
  auto* toolbar_button_provider = ToolbarButtonProvider::From(browser_);
  CHECK(toolbar_button_provider);

  // `AutofillBubbleHandlerImpl` depends on the ToolbarButtonProvider so it must
  // be constructed following the check above.
  autofill_bubble_handler_ =
      std::make_unique<autofill::AutofillBubbleHandlerImpl>(
          browser_.get(), toolbar_button_provider);

  auto* const frame_view = GetFrameView();
  frame_view->OnBrowserViewInitViewsComplete();
  frame_view->UpdateMinimumSize();
  using_native_frame_ = browser_widget_->ShouldUseNativeFrame();

  // Want to show this promo, but not right at startup.
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&BrowserView::MaybeShowReadingListInSidePanelIPH,
                     GetAsWeakPtr()),
      base::Minutes(5));

  // Accessible name of the tab is dependent on the visibility state of the chip
  // view, so it needs to be made aware of any changes.
  if (auto* chip = SafeInvoke(toolbar_.get())
                       .Then(&ToolbarView::location_bar)
                       .Then(&LocationBar::GetChipController)
                       .Then(&ChipController::chip)
                       .get()) {
    chip_visibility_subscription_ = chip->AddVisibilityCallback(
        base::BindRepeating(&BrowserView::UpdateAccessibleNameForAllTabs,
                            weak_ptr_factory_.GetWeakPtr()));
  }

  if (auto* const vertical_tab_strip_state_controller =
          tabs::VerticalTabStripStateController::From(browser_)) {
    if (vertical_tab_strip_state_controller->ShouldDisplayVerticalTabs()) {
      vertical_tab_strip_region_view_->InitializeTabStrip();
    } else {
      horizontal_tab_strip_region_view_->InitializeTabStrip();
    }
  }

  dialog_anchor_ = std::make_unique<views::ViewSubregionAnchor>(
      kBrowserDialogAnchorElementId, *this);
  fallback_popup_anchor_ = std::make_unique<views::ViewSubregionAnchor>(
      kFallbackPopupAnchorElementId, *this);

  initialized_ = true;
#if BUILDFLAG(IS_MAC)
  magican::RestoreWorkspaceWindow(
      *browser_, base::BindOnce(
                     [](base::WeakPtr<BrowserView> view) {
                       if (view && view->GetWidget() && view->GetFrameView()) {
                         view->GetFrameView()->InvalidateLayout();
                       }
                     },
                     weak_ptr_factory_.GetWeakPtr()));
#elif BUILDFLAG(IS_LINUX)
  linux_workspace_session_ =
      magican::startup::LinuxWorkspaceWindowSession::Restore(
          *browser_, base::BindRepeating(
                         [](base::WeakPtr<BrowserView> view) {
                           if (!view || !view->GetWidget() || !view->GetFrameView()) {
                             return;
                           }
                           view->GetFrameView()->InvalidateLayout();
                           if (view->browser_->IsActive()) {
                             magican::theme::RefreshLinuxPrincipalLook(
                                 *view->browser_);
                           }
                           const auto owner = view->browser_->GetWeakPtr();
                           auto* strip = owner->GetTabStripModel();
                           std::vector<base::WeakPtr<content::WebContents>> tabs;
                           for (int index = 0; index < strip->count(); ++index) {
                             auto* tab = strip->GetWebContentsAt(index);
                             if (chrome::IsPackagedMagicanUiUrl(tab->GetLastCommittedURL())) {
                               tabs.push_back(tab->GetWeakPtr());
                             }
                           }
                           // The app reads identity once per document. Renew its
                           // document stamp when the native binding changes.
                           for (const auto& tab : tabs) {
                             if (!owner || owner->IsDeleteScheduled() || !tab ||
                                 owner->GetTabStripModel()->GetIndexOfWebContents(tab.get()) ==
                                     TabStripModel::kNoTab ||
                                 !chrome::IsPackagedMagicanUiUrl(tab->GetLastCommittedURL()) ||
                                 tab->GetController().GetPendingEntry()) {
                               continue;
                             }
                             tab->GetController().Reload(content::ReloadType::NORMAL,
                                                         /*check_for_repost=*/true);
                           }
                         },
                         weak_ptr_factory_.GetWeakPtr()));
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (composer_bar_) {
    composer_bar_->Load();
  }
  if (notifiers_) {
    notifiers_->Load(&*browser_);
  }
#endif
  if (left_loom_rail_) {
    left_loom_input_ = std::make_unique<LeftLoomInput>(*this);
  }
#if BUILDFLAG(IS_MAC)
  if ((notifiers_ || left_loom_rail_) && !magican_startup_listener_) {
    magican_startup_listener_ =
        magican::startup::GetStartupSession().AddListener(base::BindRepeating(
            &BrowserView::OnMagicanStartupStateChanged,
            weak_ptr_factory_.GetWeakPtr()));
    UpdateMagicanAccountChrome();
  }
  if (magican_account_chrome_hidden_) {
    return;
  }
#endif
  if (left_loom_rail_) {
    magican::LoadLeftLoomDocument(*left_loom_rail_);
  }
}

#if BUILDFLAG(IS_MAC)
void BrowserView::OnMagicanStartupStateChanged(uintptr_t profile_key,
                                              bool auth_lost) {
  if (profile_key != reinterpret_cast<uintptr_t>(GetProfile())) {
    return;
  }
  if (auth_lost && notifiers_) {
    // Retire the revision before any queued producer update can use it.
    notifiers_->InvalidatePage();
  }
  // A credential can be retired by a native command on an embedded document.
  // Do not destroy that document within its own Mojo dispatch.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&BrowserView::UpdateMagicanAccountChrome,
                                weak_ptr_factory_.GetWeakPtr()));
}

void BrowserView::UpdateMagicanAccountChrome() {
  if (!initialized_ || suppress_layout_for_teardown_) {
    return;
  }
  auto& startup = magican::startup::GetStartupSession();
  const auto key = reinterpret_cast<uintptr_t>(GetProfile());
  using State = magican::startup::StartupSession::AcquisitionState;
  const State state = startup.acquisition_state(key);
  const bool startup_peer_expected =
      !magican::startup::RequiresWorkspaceWindowSession(*browser_) &&
      startup.RequiresNativeCustody(key);
  const bool awaiting_custody =
      startup_peer_expected && !startup.VerifiedScope(key);
  const bool hidden = awaiting_custody &&
                      (state == State::kSignIn || state == State::kSignInAgain);
  if (notifiers_) {
    notifiers_->SetStartupPeerExpected(startup_peer_expected);
    notifiers_->SetStartupPublishersSuspended(
        hidden || (awaiting_custody && state == State::kConnecting));
  }
  if (magican_account_chrome_hidden_ == hidden) {
    return;
  }
  magican_account_chrome_hidden_ = hidden;
  if (left_loom_rail_) {
    if (hidden) {
      if (left_loom_input_) {
        left_loom_input_->Dismiss(/*restore_focus=*/false);
      }
      magican::ResetLeftLoomDocument(*left_loom_rail_);
      auto* controller = tabs::VerticalTabStripStateController::From(browser_);
      left_loom_coordinator_->SetLoomLoading(false);
      left_loom_coordinator_->SetLoomAvailable(
          false, controller && controller->GetPreferredCollapsed());
      left_loom_dock_chosen_ = false;
      UpdateLeftLoomTabCollapse();
    } else {
      magican::LoadLeftLoomDocument(*left_loom_rail_);
    }
  }
  if (notifiers_) {
    notifiers_->InvalidatePage();
    UpdateNotifiersLayout();
  }
  InvalidateLayout();
}
#endif

void BrowserView::RemovedFromWidget() {
  CHECK(GetFocusManager());
#if BUILDFLAG(IS_WIN)
  pip_exclusion_observer_.reset();
#endif

  focus_manager_observation_.Reset();
}

void BrowserView::PaintChildren(const views::PaintInfo& paint_info) {
  if (GetWidget()) {
    GetWidget()->GetCompositor()->RequestSuccessfulPresentationTimeForNextFrame(
        base::BindOnce(&BrowserView::OnFirstPresentation,
                       weak_ptr_factory_.GetWeakPtr()));
  }

  views::ClientView::PaintChildren(paint_info);

  static bool did_first_paint = false;
  if (!did_first_paint) {
    did_first_paint = true;
    startup_metric_utils::GetBrowser().RecordBrowserWindowFirstPaint(
        base::TimeTicks::Now());
  }
}

void BrowserView::OnThemeChanged() {
  views::ClientView::OnThemeChanged();
  if (!initialized_) {
    return;
  }

  FrameColorsChanged();
}

bool BrowserView::GetDropFormats(
    int* formats,
    std::set<ui::ClipboardFormatType>* format_types) {
  return views::ClientView::GetDropFormats(formats, format_types);
}

bool BrowserView::AreDropTypesRequired() {
  return true;
}

bool BrowserView::CanDrop(const ui::OSExchangeData& data) {
  return false;
}

void BrowserView::OnDragEntered(const ui::DropTargetEvent& event) {
  // TODO(421465978): Investigate if these drag related methods are necessary
  // without WebUITabStrip.
}

views::View* BrowserView::GetViewByElementId(ui::ElementIdentifier element_id) {
  NOTREACHED()
      << "Use BrowserElements isntead when searching the entire browser";
}

const views::View* BrowserView::GetViewByElementId(
    ui::ElementIdentifier element_id) const {
  NOTREACHED()
      << "Use BrowserElements isntead when searching the entire browser";
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, ui::AcceleratorTarget overrides:

bool BrowserView::CanOpenMagicanTabOverview() const {
  return left_loom_coordinator_ &&
         left_loom_rail_policy_ != LeftLoomRailPolicy::kLite &&
         vertical_tab_strip_region_view_ &&
         vertical_tab_strip_region_view_->IsDrawn();
}

void BrowserView::OpenMagicanTabOverview() {
  if (CanOpenMagicanTabOverview()) {
    magican::TabOverviewHost::Show(browser_);
  }
}

bool BrowserView::AcceleratorPressed(const ui::Accelerator& accelerator) {
#if BUILDFLAG(IS_MAC)
  // Forward accelerators to ExclusiveAccessManager to handle Esc press-and-hold
  // fullscreen exit when native UI has focus on macOS (crbug.com/460745767).
  NativeWebKeyboardEvent native_event(accelerator.ToKeyEvent());
  if (ExclusiveAccessManager::From(browser_)->HandleUserKeyEvent(
          native_event)) {
    return true;
  }
#endif

#if BUILDFLAG(IS_MAC)
  if (CanOpenMagicanTabOverview() &&
      accelerator == ui::Accelerator(ui::VKEY_OEM_5,
                                     ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN)) {
    if (!accelerator.IsRepeat()) {
      OpenMagicanTabOverview();
    }
    return true;
  }
  constexpr int kComposerSplitModifiers = ui::EF_COMMAND_DOWN | ui::EF_ALT_DOWN;
  if (composer_bar_ &&
      (accelerator == ui::Accelerator(ui::VKEY_LEFT, kComposerSplitModifiers) ||
       accelerator ==
           ui::Accelerator(ui::VKEY_RIGHT, kComposerSplitModifiers)) &&
      FocusComposerSplitSide(accelerator.key_code() == ui::VKEY_LEFT)) {
    return true;
  }
  if (magican::HandleWorkspaceAccelerator(*browser_, accelerator)) {
    return true;
  }
  if (notifiers_ &&
      accelerator == ui::Accelerator(ui::VKEY_DOWN,
                                     ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN)) {
    return accelerator.IsRepeat() ||
           notifiers_->SendCommand(
               magican::mojom::NotifiersCommand::kOpenUrgent);
  }
#endif

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (notifiers_ &&
      accelerator == ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE) &&
      GetFocusManager() && GetFocusManager()->GetFocusedView() &&
      notifiers_->Contains(GetFocusManager()->GetFocusedView()) &&
      notifiers_->SendCommand(magican::mojom::NotifiersCommand::kDismiss)) {
    if (GetFocusManager()->GetFocusedView() &&
        notifiers_->Contains(GetFocusManager()->GetFocusedView())) {
      if (auto* page = GetActiveContentsWebView()) {
        page->RequestFocus();
      }
    }
    return true;
  }
#endif

  if (accelerator == ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE) &&
      DismissLeftRailPeekForEscape()) {
    return true;
  }

  if (HasLeftLoomShortcut() &&
      accelerator == magican::DoorsHost::LoomShortcut()) {
    if (accelerator.IsRepeat()) {
      return true;
    }
    if (magican::DoorsHost::CloseIfOpen(browser_)) {
      return true;
    }
    const auto* tabs_controller =
        tabs::VerticalTabStripStateController::From(browser_);
    if (TabDragController::IsActive() || left_loom_resize_start_ ||
        (tabs_controller && tabs_controller->IsResizing())) {
      return true;
    }
    if (left_loom_coordinator_->IsLoomPeeking() && !CanFitLoomForShortcut() &&
        DismissLeftRailPeekForEscape()) {
      return true;
    }
    if (auto* widget = GetWidget()) {
      widget->LayoutRootViewIfNecessary();
    }
    if ((!IsFullscreen() || IsToolbarVisible()) && IsLeftLoomRailReserved() &&
        left_loom_coordinator_->IsLoomDocked()) {
      OnLeftLoomDocumentEvent(magican::LeftLoomDocumentEvent::kFold);
      if (auto* page = GetActiveContentsWebView()) {
        page->RequestFocus();
      }
    } else if (ShouldUseLoomFallback(
                   FocusLeftLoomImpl(/*from_shortcut=*/true))) {
      magican::DoorsHost::ShowLoomPeek(browser_);
    }
    return true;
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  constexpr int kSearchModifier =
      BUILDFLAG(IS_MAC) ? ui::EF_COMMAND_DOWN : ui::EF_CONTROL_DOWN;
  if (accelerator == ui::Accelerator(ui::VKEY_K, kSearchModifier) &&
      FocusComposerCommand()) {
    return true;
  }
#endif

  int command_id;
  // Though AcceleratorManager should not send unknown |accelerator| to us, it's
  // still possible the command cannot be executed now.
  if (!FindCommandIdForAccelerator(accelerator, &command_id)) {
    return false;
  }

  UpdateAcceleratorMetrics(accelerator, command_id);

  if (command_id == IDC_CLEAR_BROWSING_DATA) {
    views::ElementTrackerViews::GetInstance()->NotifyCustomEvent(
        browsing_data_important_sites_util::
            kOpenClearBrowsingDataDialogViaAcceleratorEventId,
        this);
  }

  actions::ActionInvocationContext context;
  context.SetProperty(chrome::kActionInvocationSourceKey,
                      chrome::ActionInvocationSource::kKeyboardShortcut);

  if (command_id == IDC_SHOW_READING_MODE) {
    context.SetProperty(
        kSidePanelOpenTriggerKey,
        static_cast<std::underlying_type_t<SidePanelOpenTrigger>>(
            SidePanelOpenTrigger::kReadAnythingKeyboardShortcut));
  }

  return chrome::ExecuteCommandWithContext(
      browser_.get(), command_id, std::move(context), accelerator.time_stamp());
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, infobars::InfoBarContainer::Delegate overrides:

void BrowserView::InfoBarContainerStateChanged(bool is_animating) {
  ToolbarSizeChanged(is_animating);
}

void BrowserView::LoadingAnimationTimerCallback() {
  LoadingAnimationCallback(base::TimeTicks::Now());
}

void BrowserView::LoadingAnimationCallback(base::TimeTicks timestamp) {
  // Loading callbacks may trigger during Widget destruction after it has closed
  // (in response to visibility change callbacks for e.g.). In such cases early
  // return to avoid dereferencing partially torn-down state.
  if (!GetWidget() || GetWidget()->IsClosed()) {
    return;
  }

  if (GetSupportsTabStrip()) {
    // Loading animations are shown in the tab for tabbed windows. Update them
    // even if the tabstrip isn't currently visible so they're in the right
    // state when it returns.
    tab_strip_view()->UpdateLoadingAnimations(timestamp -
                                              loading_animation_start_);
  }

  if (ShouldShowWindowIcon()) {
    WebContents* web_contents =
        browser_->GetTabStripModel()->GetActiveWebContents();
    // GetActiveWebContents can return null for example under Purify when
    // the animations are running slowly and this function is called on a timer
    // through LoadingAnimationCallback.
    GetFrameView()->UpdateThrobber(web_contents && web_contents->IsLoading());
  }
}

#if BUILDFLAG(IS_WIN)
void BrowserView::CreateJumpList() {
  // Ensure that this browser's Profile has a JumpList so that the JumpList is
  // kept up to date.
  JumpListFactory::GetForProfile(browser_->GetProfile());
}
#endif

BrowserFrameView* BrowserView::GetFrameView() {
  return browser_widget_ ? browser_widget_->GetFrameView() : nullptr;
}

const BrowserFrameView* BrowserView::GetFrameView() const {
  return browser_widget_ ? browser_widget_->GetFrameView() : nullptr;
}

BrowserViewLayout* BrowserView::GetBrowserViewLayout() const {
  return static_cast<BrowserViewLayout*>(GetLayoutManager());
}

bool BrowserView::MaybeShowBookmarkBar(WebContents* contents) {
  const bool show_bookmark_bar =
      contents &&
      WindowFeatureController::From(browser_)->SupportsWindowFeature(
          WindowFeatureController::WindowFeature::kFeatureBookmarkBar);
  if (!show_bookmark_bar && !bookmark_bar_view_) {
    return false;
  }

  if (!bookmark_bar_view_) {
    auto* factory = UIControllerFactory::From(browser_.get());
    auto controller = factory->CreateBookmarkBarController();
    detached_bookmark_bar_view_ = std::make_unique<BookmarkBarView>(
        browser_.get(), std::move(controller), this);
    bookmark_bar_view_ = detached_bookmark_bar_view_.get();
    bookmark_bar_view_->SetBookmarkBarState(
        bookmark_bar_state(), BookmarkBar::DONT_ANIMATE_STATE_CHANGE);
    GetBrowserViewLayout()->set_bookmark_bar(bookmark_bar_view_);
  }

  // BrowserViewLayout is responsible for handling the final visibility and
  // animation of the BookmarkBar.
  bool needs_layout = false;
  if (show_bookmark_bar && detached_bookmark_bar_view_) {
    // Add the bookmark bar to the view hierarchy if it might be shown.
    top_container_->AddChildView(std::move(detached_bookmark_bar_view_));
    // Make sure the contents separator is painted last as the background for
    // BookmarkVieBar may paint over it otherwise.
    top_container_->ReorderChildView(top_container_separator_,
                                     top_container_->children().size());
    needs_layout = true;
  } else if (!show_bookmark_bar && !detached_bookmark_bar_view_) {
    // Remove the bookmark bar from the view hierarchy if it should be hidden.
    detached_bookmark_bar_view_ =
        top_container_->RemoveChildViewT(bookmark_bar_view_);
    needs_layout = true;
  }

  // Check for updates to the desired size.
  if (bookmark_bar_view_->GetPreferredSize().height() !=
      bookmark_bar_view_->height()) {
    needs_layout = true;
  }

  return needs_layout;
}

bool BrowserView::MaybeShowInfoBar(WebContents* contents) {
  // TODO(beng): Remove this function once the interface between
  //             InfoBarContainer and WebContents and this
  //             view is sorted out.
  return true;
}

bool BrowserView::MaybeUpdateSplitView(content::WebContents* contents) {
  const bool current_state = multi_contents_view_->IsInSplitView();
  const tabs::TabInterface* const new_tab =
      contents ? tabs::TabInterface::GetFromContents(contents) : nullptr;
  const bool updated_state =
      new_tab && new_tab->IsSplit() &&
      !exclusive_access_context_->GetExclusiveAccessManager()
           ->fullscreen_controller()
           ->IsTabFullscreen();

  if (updated_state) {
    split_tabs::SplitTabData* split_data =
        browser_->GetTabStripModel()->GetSplitData(new_tab->GetSplit().value());
    multi_contents_view_->ShowSplitView(*split_data->visual_data());
  } else if (current_state != updated_state) {
    multi_contents_view_->CloseSplitView();
  } else {
    return false;
  }

  return true;
}

bool BrowserView::MaybeUpdateDevtools(content::WebContents* contents) {
  const tabs::TabInterface* const new_tab =
      contents ? tabs::TabInterface::GetFromContents(contents) : nullptr;
  auto* devtools_ui_controller = DevtoolsUIController::From(browser_.get());
  if (!devtools_ui_controller) {
    return false;
  }

  bool devtools_layout_updated = false;
  if (IsInSplitView()) {
    std::optional<split_tabs::SplitTabId> split_tab_id = new_tab->GetSplit();
    CHECK(split_tab_id.has_value());
    split_tabs::SplitTabData* split_data =
        browser_->GetTabStripModel()->GetSplitData(split_tab_id.value());
    std::vector<tabs::TabInterface*> split_tabs = split_data->ListTabs();
    for (tabs::TabInterface* tab : split_tabs) {
      devtools_layout_updated |=
          devtools_ui_controller->UpdateDevtools(tab->GetContents(), false);
    }
  } else {
    devtools_layout_updated =
        devtools_ui_controller->UpdateDevtools(contents, false);
  }
  return devtools_layout_updated;
}

void BrowserView::UpdateUIForContents(WebContents* contents,
                                      bool should_layout_immediately) {
  TRACE_EVENT0("ui", "BrowserView::UpdateUIForContents");
  bool needs_layout = MaybeShowBookmarkBar(contents);

  // TODO(jamescook): This function always returns true. Remove it and figure
  // out when layout is actually required.
  needs_layout |= MaybeShowInfoBar(contents);

  needs_layout |= MaybeUpdateSplitView(contents);

  needs_layout |= MaybeUpdateDevtools(contents);

  if (needs_layout) {
    if (should_layout_immediately) {
      DeprecatedLayoutImmediately();
    } else {
      InvalidateLayout();
    }
  }
}

void BrowserView::UpdateFastResizeForContentViews(bool fast_resize) {
  for (auto* contents_web_view : GetAllVisibleContentsWebViews()) {
    contents_web_view->SetFastResize(fast_resize);
  }
}

int BrowserView::GetClientAreaTop() {
  views::View* top_view = toolbar_;

  // Get the top of the top view in browser view coordinates.
  return views::View::ConvertPointToTarget(top_view, this, top_view->origin())
      .y();
}

void BrowserView::PrepareFullscreen(bool fullscreen) {
  if (top_controls_slide_controller_) {
    top_controls_slide_controller_->OnBrowserFullscreenStateWillChange(
        fullscreen);
  }

  if (LocationBar* const location_bar = GetLocationBar()) {
    if (OmniboxPopupView* const popup_view =
            location_bar->GetOmniboxPopupView()) {
      popup_view->OnFullscreenTransitionStarting();
    }
  }

  // Reduce jankiness during the following position changes by:
  //   * Hiding the window until it's in the final position
  //   * Ignoring all intervening layout attempts, which would resize the
  //     webpage and thus are slow and look ugly (enforced via
  //     |in_process_fullscreen_|).
  if (fullscreen) {
    // Move focus out of the location bar if necessary.
    LocationBar* location_bar = GetLocationBar();
    if (location_bar && location_bar->IsFocusWithin()) {
      views::FocusManager* focus_manager = GetFocusManager();
      CHECK(focus_manager, base::NotFatalUntil::M162);
      focus_manager->ClearFocus();
    }

    if (auto* const fullscreen_control_host =
            FullscreenControlHost::From(browser_.get())) {
      fullscreen_control_host->OnEnterFullscreen();
    }
  } else {
    // Hide the fullscreen bubble as soon as possible, since the mode toggle can
    // take enough time for the user to notice.
    exclusive_access_context_->DestroyAnyExclusiveAccessBubble();

    if (auto* const fullscreen_control_host =
            FullscreenControlHost::From(browser_.get())) {
      fullscreen_control_host->OnExitFullscreen();
    }

    // Clear the active web contents when exiting a tab fullscreen to prepare
    // to reshow the split view after toolbar sizing.
    const tabs::TabInterface* active_tab =
        browser_->GetTabStripModel()->GetActiveTab();
    if (!IsInSplitView() && active_tab && active_tab->IsSplit()) {
      multi_contents_view_->GetActiveContentsView()->SetWebContents(nullptr);
    }
  }
}

void BrowserView::ProcessFullscreen(bool fullscreen, const int64_t display_id) {
  CHECK(!base::FeatureList::IsEnabled(features::kAsyncFullscreenWindowState));

  if (in_process_fullscreen_) {
    return;
  }
  in_process_fullscreen_ = true;

  PrepareFullscreen(fullscreen);

  // TODO(b/40276379): Move this out from ProcessFullscreen.
  // RequestFullscreen() executes lower-layer platform widget and window manager
  // operations. On some platforms or window configurations, synchronous event
  // processing during window resize or display transitions can result in window
  // closure and the destruction of `this`. Capture a WeakPtr to verify that
  // `this` remains valid before continuing with post-transition processing and
  // layout updates.
  base::WeakPtr<BrowserView> weak_this = GetAsWeakPtr();
  RequestFullscreen(fullscreen, display_id);
  if (!weak_this) {
    return;
  }

#if !BUILDFLAG(IS_MAC)
  // On Mac platforms, FullscreenStateChanged() is invoked from
  // BrowserNativeWidgetMac::OnWindowFullscreenTransitionComplete when the
  // asynchronous fullscreen transition is complete. On other platforms, there
  // is no asynchronous transition so we synchronously invoke the function.
  FullscreenStateChanged();
#endif

  // Undo our anti-jankiness hacks and force a re-layout.
  in_process_fullscreen_ = false;
  ToolbarSizeChanged(false);
  GetFrameView()->OnFullscreenStateChanged();

  // Reshow the split view after completing the toolbar sizing.
  const tabs::TabInterface* active_tab =
      browser_->GetTabStripModel()->GetActiveTab();
  if (!fullscreen && active_tab && active_tab->IsSplit()) {
    ShowSplitView(GetActiveContentsWebView()->HasFocus() ||
                  !GetFocusManager()->GetFocusedView());
  }
}

void BrowserView::RequestFullscreen(bool fullscreen, int64_t display_id) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN) || BUILDFLAG(IS_CHROMEOS)
  // Request target display fullscreen from lower layers on supported platforms.
  browser_widget_->SetFullscreen(fullscreen, display_id);
#else   // BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN) || BUILDFLAG(IS_CHROMEOS)
  // TODO(crbug.com/40111909): Reimplement this at lower layers on all
  // platforms.
  if (fullscreen && display_id != display::kInvalidDisplayId) {
    display::Screen* screen = display::Screen::Get();
    display::Display display;
    display::Display current_display =
        screen->GetDisplayNearestWindow(GetNativeWindow());
    if (screen && screen->GetDisplayWithDisplayId(display_id, &display) &&
        current_display.id() != display_id) {
      // Fullscreen windows must exit fullscreen to move to another display.
      if (IsFullscreen()) {
        browser_widget_->SetFullscreen(false);

        // Activate the window to give it input focus and bring it to the front
        // of the z-order. This prevents an inactive fullscreen window from
        // occluding the active window receiving key events on Linux, and also
        // prevents an inactive fullscreen window and its exit bubble from being
        // occluded by the active window on Chrome OS.
        Activate();
      }

      const bool was_maximized = IsMaximized();
      if (restore_pre_fullscreen_bounds_callback_.is_null()) {
        // Use GetBounds(), rather than GetRestoredBounds(), when the window is
        // not maximized, to restore snapped window bounds on fullscreen exit.
        // TODO(crbug.com/40111909): Support lower-layer fullscreen-on-display.
        const gfx::Rect bounds_to_restore =
            was_maximized ? GetRestoredBounds() : GetBounds();
        restore_pre_fullscreen_bounds_callback_ = base::BindOnce(
            [](base::WeakPtr<BrowserView> view, const gfx::Rect& bounds,
               bool maximize) {
              if (view && view->browser_widget()) {
                // Adjust restored bounds to be on-screen, in case the original
                // screen was disconnected or repositioned during fullscreen.
                view->browser_widget()->SetBoundsConstrained(bounds);
                if (maximize) {
                  view->Maximize();
                }
              }
            },
            weak_ptr_factory_.GetWeakPtr(), bounds_to_restore, was_maximized);
      }

      // Restore the window as needed, so it can be moved to the target display.
      // TODO(crbug.com/40111909): Support lower-layer fullscreen-on-display.
      if (was_maximized) {
        Restore();
      }
      SetBounds({display.work_area().origin(),
                 browser_widget_->GetWindowBoundsInScreen().size()});
    }
  }
  browser_widget_->SetFullscreen(fullscreen);
  if (!fullscreen && restore_pre_fullscreen_bounds_callback_) {
    std::move(restore_pre_fullscreen_bounds_callback_).Run();
  }
#endif  // BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN) || BUILDFLAG(IS_CHROMEOS)
}

void BrowserView::LoadAccelerators() {
  views::FocusManager* focus_manager = GetFocusManager();
  CHECK(focus_manager, base::NotFatalUntil::M162);

  if (HasLeftLoomShortcut()) {
    focus_manager->RegisterAccelerator(magican::DoorsHost::LoomShortcut(),
                                       ui::AcceleratorManager::kNormalPriority,
                                       this);
#if !BUILDFLAG(IS_MAC)
    focus_manager->RegisterAccelerator(
        ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE),
        ui::AcceleratorManager::kNormalPriority, this);
#endif
  }

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (notifiers_) {
#if BUILDFLAG(IS_MAC)
    const bool register_escape = true;
#else
    const bool register_escape = !HasLeftLoomShortcut();
#endif
    if (register_escape) {
      focus_manager->RegisterAccelerator(
          ui::Accelerator(ui::VKEY_ESCAPE, ui::EF_NONE),
          ui::AcceleratorManager::kNormalPriority, this);
    }
  }
#endif

#if BUILDFLAG(IS_MAC)
  if (left_loom_coordinator_ && vertical_tab_strip_region_view_) {
    focus_manager->RegisterAccelerator(
        ui::Accelerator(ui::VKEY_OEM_5,
                        ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN),
        ui::AcceleratorManager::kNormalPriority, this);
  }
  if (magican::WorkspaceSwitcherEnabled(*browser_)) {
    for (int key = ui::VKEY_1; key <= ui::VKEY_9; ++key) {
      focus_manager->RegisterAccelerator(
          ui::Accelerator(static_cast<ui::KeyboardCode>(key),
                          ui::EF_CONTROL_DOWN),
          ui::AcceleratorManager::kNormalPriority, this);
    }
  }
  if (notifiers_) {
    focus_manager->RegisterAccelerator(
        ui::Accelerator(ui::VKEY_DOWN, ui::EF_ALT_DOWN | ui::EF_COMMAND_DOWN),
        ui::AcceleratorManager::kNormalPriority, this);
  }
  if (composer_bar_) {
    focus_manager->RegisterAccelerator(
        ui::Accelerator(ui::VKEY_K, ui::EF_COMMAND_DOWN),
        ui::AcceleratorManager::kNormalPriority, this);
    for (auto key : {ui::VKEY_LEFT, ui::VKEY_RIGHT}) {
      focus_manager->RegisterAccelerator(
          ui::Accelerator(key, ui::EF_COMMAND_DOWN | ui::EF_ALT_DOWN),
          ui::AcceleratorManager::kNormalPriority, this);
    }
  }
#endif

  // Let's fill our own accelerator table.
  const bool is_app_mode = IsRunningInForcedAppMode();
#if BUILDFLAG(IS_CHROMEOS)
  const bool is_captive_portal_signin_window =
      browser_->GetProfile()->IsOffTheRecord() &&
      browser_->GetProfile()->GetOTRProfileID().IsCaptivePortal();
#endif
  const std::vector<AcceleratorMapping> accelerator_list(GetAcceleratorList());
  for (const auto& entry : accelerator_list) {
    // In app mode, only allow accelerators of allowlisted commands to pass
    // through.
    if (is_app_mode &&
        !IsCommandAllowedInAppMode(
            entry.command_id,
            browser()->GetType() == BrowserWindowInterface::Type::TYPE_POPUP)) {
      continue;
    }

#if BUILDFLAG(IS_CHROMEOS)
    if (is_captive_portal_signin_window) {
      int command = entry.command_id;
      // Captive portal signin uses an OTR profile without history.
      if (command == IDC_SHOW_HISTORY) {
        continue;
      }
      // The NewTab command expects navigation to occur in the same browser
      // window. For captive portal signin this is not the case, so hide these
      // to reduce confusion.
      if (command == IDC_NEW_TAB || command == IDC_NEW_TAB_TO_RIGHT ||
          command == IDC_CREATE_NEW_TAB_GROUP) {
        continue;
      }
    }
#endif

    ui::Accelerator accelerator(entry.keycode, entry.modifiers);
    accelerator_table_[accelerator] = entry.command_id;

    // Also register with the focus manager.
    focus_manager->RegisterAccelerator(
        accelerator, ui::AcceleratorManager::kNormalPriority, this);
  }

#if BUILDFLAG(IS_MAC)
  // Register the Esc accelerators (both press and release) to ensure they are
  // sent to the ExclusiveAccessManager for press-and-hold fullscreen exit.
  // This is only needed on macOS due to AppKit fullscreen transitions leaving
  // focus on native UI (crbug.com/460745767).
  //
  // On non-macOS platforms: FocusManager::RedirectAcceleratorToParentWidget()
  // would route unhandled Esc releases from bubble dialogs (e.g. after a
  // dropdown menu closes) to BrowserView, causing the bubble to lose focus and
  // close unexpectedly (crbug.com/576592761).
  ui::Accelerator escape_pressed(ui::VKEY_ESCAPE, ui::EF_NONE,
                                 ui::Accelerator::KeyState::PRESSED);
  if (accelerator_table_.find(escape_pressed) == accelerator_table_.end()) {
    focus_manager->RegisterAccelerator(
        escape_pressed, ui::AcceleratorManager::kNormalPriority, this);
  }

  ui::Accelerator escape_released(ui::VKEY_ESCAPE, ui::EF_NONE,
                                  ui::Accelerator::KeyState::RELEASED);
  if (accelerator_table_.find(escape_released) == accelerator_table_.end()) {
    focus_manager->RegisterAccelerator(
        escape_released, ui::AcceleratorManager::kNormalPriority, this);
  }
#endif
}

int BrowserView::GetCommandIDForAppCommandID(int app_command_id) const {
#if BUILDFLAG(IS_WIN)
  switch (app_command_id) {
    // NOTE: The order here matches the APPCOMMAND declaration order in the
    // Windows headers.
    case APPCOMMAND_BROWSER_BACKWARD:
      return IDC_BACK;
    case APPCOMMAND_BROWSER_FORWARD:
      return IDC_FORWARD;
    case APPCOMMAND_BROWSER_REFRESH:
      return IDC_RELOAD;
    case APPCOMMAND_BROWSER_HOME:
      return IDC_HOME;
    case APPCOMMAND_BROWSER_STOP:
      return IDC_STOP;
    case APPCOMMAND_BROWSER_SEARCH:
      return IDC_FOCUS_SEARCH;
    case APPCOMMAND_HELP:
      return IDC_HELP_PAGE_VIA_KEYBOARD;
    case APPCOMMAND_NEW:
      return IDC_NEW_TAB;
    case APPCOMMAND_OPEN:
      return IDC_OPEN_FILE;
    case APPCOMMAND_CLOSE:
      return IDC_CLOSE_TAB;
    case APPCOMMAND_SAVE:
      return IDC_SAVE_PAGE;
    case APPCOMMAND_PRINT:
      return IDC_PRINT;
    case APPCOMMAND_COPY:
      return IDC_COPY;
    case APPCOMMAND_CUT:
      return IDC_CUT;
    case APPCOMMAND_PASTE:
      return IDC_PASTE;

      // TODO(pkasting): http://b/1113069 Handle these.
    case APPCOMMAND_UNDO:
    case APPCOMMAND_REDO:
    case APPCOMMAND_SPELL_CHECK:
    default:
      return -1;
  }
#else
  // App commands are Windows-specific so there's nothing to do here.
  return -1;
#endif
}

void BrowserView::UpdateAcceleratorMetrics(const ui::Accelerator& accelerator,
                                           int command_id) {
  if (!accelerator.IsRepeat()) {
    base::UmaHistogramSparse("Browser.Shortcuts.TriggeredCommandId",
                             command_id);
  }

  const ui::KeyboardCode key_code = accelerator.key_code();
  if (command_id == IDC_HELP_PAGE_VIA_KEYBOARD && key_code == ui::VKEY_F1) {
    base::RecordAction(UserMetricsAction("ShowHelpTabViaF1"));
  }

  if (command_id == IDC_BOOKMARK_THIS_TAB) {
    UMA_HISTOGRAM_ENUMERATION("Bookmarks.EntryPoint",
                              BookmarkEntryPoint::kAccelerator);
  }
  if (command_id == IDC_NEW_TAB &&
      WindowFeatureController::From(browser_)->SupportsWindowFeature(
          WindowFeatureController::WindowFeature::kFeatureTabStrip)) {
    TabStripModel* const model = browser_->GetTabStripModel();
    const auto group_id = model->GetTabGroupForTab(model->active_index());
    if (group_id.has_value()) {
      base::RecordAction(base::UserMetricsAction("Accel_NewTabInGroup"));
    }
  }

  if (command_id == IDC_NEW_INCOGNITO_WINDOW) {
    base::RecordAction(base::UserMetricsAction("Accel_NewIncognitoWindow"));
  }

  if (command_id == IDC_FULLSCREEN) {
    if (browser_->GetWindow()->IsFullscreen()) {
      base::RecordAction(base::UserMetricsAction("ExitFullscreen_Accelerator"));
    } else {
      base::RecordAction(
          base::UserMetricsAction("EnterFullscreen_Accelerator"));
    }
  }

#if BUILDFLAG(IS_CHROMEOS)
  // Collect information about the relative popularity of various accelerators
  // on Chrome OS.
  switch (command_id) {
    case IDC_BACK:
      if (key_code == ui::VKEY_BROWSER_BACK) {
        base::RecordAction(UserMetricsAction("Accel_Back_F1"));
      } else if (key_code == ui::VKEY_LEFT) {
        base::RecordAction(UserMetricsAction("Accel_Back_Left"));
      }
      break;
    case IDC_FORWARD:
      if (key_code == ui::VKEY_BROWSER_FORWARD) {
        base::RecordAction(UserMetricsAction("Accel_Forward_F2"));
      } else if (key_code == ui::VKEY_RIGHT) {
        base::RecordAction(UserMetricsAction("Accel_Forward_Right"));
      }
      break;
    case IDC_RELOAD:
    case IDC_RELOAD_BYPASSING_CACHE:
      if (key_code == ui::VKEY_R) {
        base::RecordAction(UserMetricsAction("Accel_Reload_R"));
      } else if (key_code == ui::VKEY_BROWSER_REFRESH) {
        base::RecordAction(UserMetricsAction("Accel_Reload_F3"));
      }
      break;
    case IDC_FOCUS_LOCATION:
      if (key_code == ui::VKEY_D) {
        base::RecordAction(UserMetricsAction("Accel_FocusLocation_D"));
      } else if (key_code == ui::VKEY_L) {
        base::RecordAction(UserMetricsAction("Accel_FocusLocation_L"));
      }
      break;
    case IDC_FOCUS_SEARCH:
      if (key_code == ui::VKEY_E) {
        base::RecordAction(UserMetricsAction("Accel_FocusSearch_E"));
      } else if (key_code == ui::VKEY_K) {
        base::RecordAction(UserMetricsAction("Accel_FocusSearch_K"));
      }
      break;
    default:
      // Do nothing.
      break;
  }
#endif
}

void BrowserView::ShowAvatarBubbleFromAvatarButton(bool is_source_accelerator) {
  // TODO(b/323362927): rename the function and equivalent shortcut ID name to
  // be more precise -- about being the same as button being pressed instead of
  // just showing the avatar bubble since the action can be modified within the
  // button itself, like dismissing some other bubbles.
  if (AvatarToolbarButtonInterface* avatar_button =
          ToolbarButtonProvider::From(browser_)
              ->GetAvatarToolbarButtonInterface()) {
    avatar_button->ButtonPressed(is_source_accelerator);
    return;
  }

  // Default behavior -- show the profile menu.
  ProfileMenuCoordinator::From(browser())->Show(is_source_accelerator);
}

void BrowserView::ShowHatsDialog(
    const std::string& site_id,
    const std::optional<std::string>& hats_histogram_name,
    const std::optional<uint64_t> hats_survey_ukm_id,
    base::OnceClosure success_callback,
    base::OnceClosure failure_callback,
    const SurveyBitsData& product_specific_bits_data,
    const SurveyStringData& product_specific_string_data) {
  // Self deleting on close.
  new HatsNextWebDialog(browser(), site_id, hats_histogram_name,
                        hats_survey_ukm_id, std::move(success_callback),
                        std::move(failure_callback), product_specific_bits_data,
                        product_specific_string_data);
}

void BrowserView::ShowIncognitoClearBrowsingDataDialog() {
  CHECK(ToolbarButtonProvider::From(browser_));
  IncognitoClearBrowsingDataDialogCoordinator::From(browser())->Show(
      IncognitoClearBrowsingDataDialog::Type::kDefaultBubble,
      ToolbarButtonProvider::From(browser_)
          ->GetAvatarToolbarButtonInterface()
          ->GetBubbleAnchor(*browser()));
}

void BrowserView::ShowIncognitoHistoryDisclaimerDialog() {
  CHECK(ToolbarButtonProvider::From(browser_));
  IncognitoClearBrowsingDataDialogCoordinator::From(browser())->Show(
      IncognitoClearBrowsingDataDialog::Type::kHistoryDisclaimerBubble,
      ToolbarButtonProvider::From(browser_)
          ->GetAvatarToolbarButtonInterface()
          ->GetBubbleAnchor(*browser()));
}

void BrowserView::UpdateWebAppStatusIconsVisiblity() {
  if (web_app_frame_toolbar()) {
    web_app_frame_toolbar()->UpdateStatusIconsVisibility();
  }
}

ExclusiveAccessContext* BrowserView::GetExclusiveAccessContext() {
  return exclusive_access_context_.get();
}

std::string BrowserView::GetWorkspace() const {
  return browser_widget_->GetWorkspace();
}

bool BrowserView::IsVisibleOnAllWorkspaces() const {
  return browser_widget_->IsVisibleOnAllWorkspaces();
}

void BrowserView::ShowEmojiPanel() {
  // Unlike modal dialogs (which drop fullscreen via SetWebContentsBlocked),
  // the emoji panel is non-modal UI that can interfere with the fullscreen
  // bubble. Drop fullscreen when showing the emoji panel to prevent UI
  // spoofing.
  base::WeakPtr<BrowserView> weak_this = GetAsWeakPtr();
  if (content::WebContents* web_contents = GetActiveWebContents()) {
    if (!web_contents->ForSecurityDropFullscreen(display::kInvalidDisplayId)) {
      return;
    }
  }
  if (!weak_this || !GetWidget() || GetWidget()->IsClosed()) {
    return;
  }
  GetWidget()->ShowEmojiPanel();
}

void BrowserView::ShowCaretBrowsingDialog() {
  CaretBrowsingDialogDelegate::Show(GetNativeWindow(),
                                    GetProfile()->GetPrefs());
}

std::unique_ptr<content::EyeDropper> BrowserView::OpenEyeDropper(
    content::RenderFrameHost* frame,
    content::EyeDropperListener* listener) {
  return ShowEyeDropper(frame, listener);
}

void BrowserView::ActivateAppModalDialog() const {
  // If another browser is app modal, flash and activate the modal browser.
  javascript_dialogs::AppModalDialogController* active_dialog =
      javascript_dialogs::AppModalDialogQueue::GetInstance()->active_dialog();
  if (!active_dialog) {
    return;
  }

  BrowserWindowInterface* modal_browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(
          active_dialog->web_contents());
  if (modal_browser && (browser_.get() != modal_browser)) {
    modal_browser->GetWindow()->FlashFrame(true);
    modal_browser->GetWindow()->Activate();
  }

  javascript_dialogs::AppModalDialogQueue::GetInstance()->ActivateModalDialog();
}

bool BrowserView::FindCommandIdForAccelerator(
    const ui::Accelerator& accelerator,
    int* command_id) const {
  auto iter = accelerator_table_.find(accelerator);
  if (iter == accelerator_table_.end()) {
    return false;
  }

  *command_id = iter->second;
  if (accelerator.IsRepeat() && !IsCommandRepeatable(*command_id)) {
    return false;
  }

  // When Enterprise Isolated Mode replaces Incognito, the New Incognito Window
  // accelerator opens an Isolated window instead. This mirrors macOS, where
  // AppController moves the key equivalent to the New Isolated Window item.
  if (*command_id == IDC_NEW_INCOGNITO_WINDOW &&
      enterprise_isolated_mode::IsolatedModeReplacesIncognito(
          browser_->GetProfile())) {
    *command_id = IDC_NEW_ISOLATED_WINDOW;
  }

  return true;
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, ExclusiveAccessContext implementation:
Profile* BrowserView::GetProfile() const {
  return browser_->GetProfile();
}

void BrowserView::OnGlobalErrorsChanged() {
  if (auto* provider = toolbar_button_provider()) {
    if (auto* control = provider->GetAppMenuControl()) {
      control->CloseMenu();
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// BrowserView, ImmersiveModeController::Observer implementation:
void BrowserView::OnImmersiveFullscreenEntered() {
  if (auto* controller =
          tabs::VerticalTabStripStateController::From(browser())) {
    vertical_tabs_enable_state_lock_ = controller->GetEnableStateLock();
  }

  if (auto* control = toolbar_button_provider()->GetAppMenuControl()) {
    control->CloseMenu();
  }

  ReparentTopContainerForStartOfImmersive();

  InvalidateLayout();
  GetWidget()->GetRootView()->DeprecatedLayoutImmediately();
}

void BrowserView::OnImmersiveFullscreenExited() {
#if BUILDFLAG(IS_CHROMEOS)
  // Ensure that entering/exiting tablet mode on ChromeOS also updates Window
  // Controls Overlay (WCO). This forces a re-check of the immersive mode flag.
  // Tablet mode implies immersive mode, so if tablet mode is enabled, this will
  // automatically disable WCO, and vice versa.
  if (AppUsesWindowControlsOverlay()) {
    UpdateWindowControlsOverlayEnabled();
  }
#endif  // BUILDFLAG(IS_CHROMEOS)

  ReparentTopContainerForEndOfImmersive();

  InvalidateLayout();
  GetWidget()->GetRootView()->DeprecatedLayoutImmediately();

  vertical_tabs_enable_state_lock_.reset();
}

void BrowserView::OnImmersiveModeControllerDestroyed() {
  ReparentTopContainerForEndOfImmersive();

  vertical_tabs_enable_state_lock_.reset();
}

void BrowserView::OnWillChangeFocus(View* focused_before, View* focused_now) {
  UpdateAccessibleNameForRootView();
}
void BrowserView::OnDidChangeFocus(View* focused_before, View* focused_now) {
  if (focused_now && left_loom_coordinator_) {
    if (left_loom_rail_ && left_loom_rail_->Contains(focused_now)) {
      left_loom_coordinator_->RecordRailFocus(/*loom=*/true);
    } else if (vertical_tab_strip_region_view_ &&
               vertical_tab_strip_region_view_->Contains(focused_now)) {
      left_loom_coordinator_->RecordRailFocus(/*loom=*/false);
    }
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_LINUX)
  if (composer_bar_ && toolbar_ && toolbar_->CanUseComposer() &&
      focused_now != composer_bar_ &&
      focused_now !=
          toolbar_->location_bar_view()->composer_identity_button()) {
    CancelComposerAddressTravel();
  }
#endif
  UpdateAccessibleNameForRootView();
}

WebAppFrameToolbarView* BrowserView::web_app_frame_toolbar() {
  return web_app_frame_toolbar_;
}

const WebAppFrameToolbarView* BrowserView::web_app_frame_toolbar() const {
  return web_app_frame_toolbar_;
}

void BrowserView::PaintAsActiveChanged() {
  // Do not propagate Browser active state changes if the Browser has already
  // been scheduled for destruction.
  if (browser_->IsDeleteScheduled()) {
    return;
  }

  const bool is_active = browser_widget_->ShouldPaintAsActive();

  // TODO: Unify semantics of "active" between the BrowserList and
  // BrowserWindowInterface clients. The latter is more accurate definition
  // where the top level window or any of its child widgets can have focus.
  if (is_active) {
    BrowserActiveStateManager::From(browser_)->DidBecomeActive();
  } else {
    BrowserActiveStateManager::From(browser_)->DidBecomeInactive();
  }

  if (web_app_frame_toolbar()) {
    web_app_frame_toolbar()->SetPaintAsActive(is_active);
  }
  FrameColorsChanged();
}

void BrowserView::FrameColorsChanged() {
  if (web_app_window_title_) {
    SkColor frame_color =
        GetFrameView()->GetFrameColor(BrowserFrameActiveState::kUseCurrent);
    SkColor caption_color =
        GetFrameView()->GetCaptionColor(BrowserFrameActiveState::kUseCurrent);
    web_app_window_title_->SetBackgroundColor(frame_color);
    web_app_window_title_->SetEnabledColor(caption_color);
  }
  GetWidget()->SetBackgroundColor(kColorToolbar);
}

void BrowserView::UpdateAccessibleNameForAllTabs() {
  for (int i = 0; i < browser()->GetTabStripModel()->count(); ++i) {
    UpdateAccessibleNameForTabAt(i);
  }
}

// TODO(crbug.com/529834985): See if we can consolidate the logic here and in
// TabView::UpdateAccessibleName/TabView::UpdateAccessibleName.
void BrowserView::UpdateAccessibleNameForTabAt(int index) {
  tabs::TabInterface* tab_interface =
      browser()->GetTabStripModel()->GetTabAtIndex(index);
  std::u16string accessible_title =
      tabs::GetAccessibleTabLabel(tab_interface, /*is_for_tab=*/true);
  views::View* tab =
      tab_strip_view()->GetTabAnchorView(tab_interface->GetHandle());
  CHECK(tab);
  if (accessible_title.empty()) {
    // Under the right conditions GetAccessibleTabLabel can return an empty
    // string.
    tab->GetViewAccessibility().SetName(
        std::string(), ax::mojom::NameFrom::kAttributeExplicitlyEmpty);
  } else {
    tab->GetViewAccessibility().SetName(accessible_title);
  }
}

void BrowserView::UpdateAccessibleNameForRootView() {
  if (GetWidget()) {
    GetWidget()->UpdateAccessibleNameForRootView();
  }
}

void BrowserView::UpdateAccessibleURLForRootView(const GURL& url) {
  if (GetWidget()) {
    GetWidget()->UpdateAccessibleURLForRootView(url);
  }
}

void BrowserView::UpdateFullscreenAllowedFromPolicy(
    bool allowed_without_policy) {
  auto* fullscreen_pref_path = prefs::kFullscreenAllowed;
  if (GetProfile()->GetPrefs()->HasPrefPath(fullscreen_pref_path)) {
    SetCanFullscreen(
        allowed_without_policy &&
        GetProfile()->GetPrefs()->GetBoolean(fullscreen_pref_path));
  }
}

void BrowserView::OnFirstPresentation(
    const viz::FrameTimingDetails& frame_timing_details) {
  if (auto* manager = InitialWebUIWindowMetricsManager::From(browser_)) {
    manager->OnBrowserWindowFirstPresentation(
        frame_timing_details.presentation_feedback.timestamp);
  }
}

#if BUILDFLAG(ENTERPRISE_SCREENSHOT_PROTECTION)
void BrowserView::ApplyScreenshotSettings(bool allow) {
#if BUILDFLAG(IS_WIN)
  CHECK_NE(GetWidget()->GetNativeWindow()->GetHost()->GetAcceleratedWidget(),
           gfx::kNullAcceleratedWidget, base::NotFatalUntil::M162);
#endif  // BUILDFLAG(IS_WIN)
  GetWidget()->SetAllowScreenshots(allow);
}
#endif  // BUILDFLAG(ENTERPRISE_SCREENSHOT_PROTECTION)

BEGIN_METADATA(BrowserView)
ADD_READONLY_PROPERTY_METADATA(gfx::Rect, FindBarBoundingBox)
ADD_READONLY_PROPERTY_METADATA(bool, TabStripVisible)
ADD_READONLY_PROPERTY_METADATA(bool, Incognito)
ADD_READONLY_PROPERTY_METADATA(bool, GuestSession)
ADD_READONLY_PROPERTY_METADATA(bool, RegularOrGuestSession)
ADD_READONLY_PROPERTY_METADATA(bool, SupportsTabStrip)
ADD_READONLY_PROPERTY_METADATA(bool, IsNormalType)
ADD_READONLY_PROPERTY_METADATA(bool, IsWebAppType)
ADD_READONLY_PROPERTY_METADATA(bool, TopControlsSlideBehaviorEnabled)
ADD_READONLY_PROPERTY_METADATA(float, TopControlsSlideBehaviorShownRatio)
END_METADATA
