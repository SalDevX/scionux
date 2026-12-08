"""The clock's panel: today, written out, over a month's calendar with week
numbers. The arrows move between months; Today goes back."""

import time

from gi.repository import Gtk

from common import Hero, button

CALENDAR = "\U000f00ed"


class Panel(Gtk.Box):
    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.VERTICAL, spacing=14)
        now = time.localtime()
        hero = Hero()
        hero.set(CALENDAR, time.strftime("%A", now),
                 time.strftime("%-d %B %Y · Week %V", now))
        self.calendar = Gtk.Calendar()
        self.calendar.set_display_options(Gtk.CalendarDisplayOptions.SHOW_HEADING
                                          | Gtk.CalendarDisplayOptions.SHOW_DAY_NAMES
                                          | Gtk.CalendarDisplayOptions.SHOW_WEEK_NUMBERS)
        self.calendar.set_can_focus(False)
        self.pack_start(hero, False, False, 0)
        self.pack_start(self.calendar, False, False, 0)
        self.pack_start(button("Today", self.today), False, False, 0)
        self.today()

    def today(self):
        now = time.localtime()
        self.calendar.select_month(now.tm_mon - 1, now.tm_year)
        self.calendar.select_day(now.tm_mday)
