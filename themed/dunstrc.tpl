[global]
font = sans 11
background = "{{ background }}ee"
foreground = "{{ foreground }}"
frame_color = "{{ accent }}"
highlight = "{{ accent }}"
frame_width = 2
corner_radius = 6
padding = 12
horizontal_padding = 12
gap_size = 6
offset = (10, 10)
origin = top-right
width = (240, 400)
timeout = 5
icon_position = left
max_icon_size = 48
mouse_left_click = do_action, close_current
mouse_right_click = close_current

[urgency_critical]
frame_color = "{{ red }}"
timeout = 0
