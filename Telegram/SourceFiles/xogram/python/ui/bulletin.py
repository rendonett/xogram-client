"""exteraGram ``ui.bulletin`` module for xogram (shown as toasts)."""

from __future__ import annotations

from xogram_runtime import native


def _show(text: str, kind: str = "info"):
    native.call_on_main(lambda: native.impl.toast(str(text), kind))


class BulletinHelper:
    DURATION_SHORT = 1500
    DURATION_LONG = 2750
    DURATION_PROLONG = 5000

    @staticmethod
    def show_info(message, fragment=None):
        _show(message, "info")

    @staticmethod
    def show_error(message, fragment=None):
        _show(message, "error")

    @staticmethod
    def show_success(message, fragment=None):
        _show(message, "success")

    @staticmethod
    def show_simple(text, icon_res_id=None, fragment=None):
        _show(text)

    @staticmethod
    def show_two_line(title, subtitle, icon_res_id=None, fragment=None):
        _show(f"{title}\n{subtitle}")

    @staticmethod
    def show_with_button(text, icon_res_id=None, button_text=None, on_click=None,
                         fragment=None, duration=None):
        _show(text)

    @staticmethod
    def show_undo(text, on_undo=None, on_action=None, subtitle=None, fragment=None):
        _show(text if not subtitle else f"{text}\n{subtitle}")
        if on_action is not None:
            native.call_on_main(on_action, 5000)

    @staticmethod
    def show_copied_to_clipboard(message=None, fragment=None):
        _show(message or "Copied to clipboard")

    @staticmethod
    def show_link_copied(is_private_link_info=False, fragment=None):
        _show("Link copied to clipboard")

    @staticmethod
    def show_file_saved_to_gallery(is_video=False, amount=1, fragment=None):
        _show("Saved")

    @staticmethod
    def show_file_saved_to_downloads(file_type_enum_name="UNKNOWN", amount=1, fragment=None):
        _show("Saved to downloads")
