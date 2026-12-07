/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * l3ds-power-dialog: what a short press of the 3DS POWER button shows on
 * the Xfce / IceWM desktop (and the "Shut down..." menu entry). Big touch-
 * and circle-pad-friendly buttons for the 400x240 screen.
 */
#include <gtk/gtk.h>

static void run(const char *cmd)
{
	GError *err = NULL;

	if (!g_spawn_command_line_async(cmd, &err)) {
		g_printerr("l3ds-power-dialog: %s: %s\n", cmd, err->message);
		g_error_free(err);
	}
}

static void on_poweroff(GtkWidget *w, gpointer win)
{
	run("setsid /usr/sbin/bye");
	gtk_widget_destroy(GTK_WIDGET(win));
}

static void on_home(GtkWidget *w, gpointer win)
{
	run("setsid /usr/sbin/home");
	gtk_widget_destroy(GTK_WIDGET(win));
}

static void on_leave(GtkWidget *w, gpointer win)
{
	run("l3ds-desktop-exit");
	gtk_widget_destroy(GTK_WIDGET(win));
}

static GtkWidget *button(const char *label, GCallback cb, GtkWidget *win)
{
	GtkWidget *b = gtk_button_new_with_mnemonic(label);
	gtk_widget_set_size_request(b, 170, 52);
	g_signal_connect(b, "clicked", cb, win);
	return b;
}

int main(int argc, char **argv)
{
	gtk_init(&argc, &argv);

	GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_window_set_title(GTK_WINDOW(win), "Power");
	gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
	gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
	gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
	gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_DIALOG);
	g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_container_set_border_width(GTK_CONTAINER(box), 8);
	gtk_container_add(GTK_CONTAINER(win), box);

	GtkWidget *lbl = gtk_label_new("Shut down the 3DS?\n"
				       "(press POWER again to power off)");
	gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
	gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);

	GtkWidget *grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
	gtk_box_pack_start(GTK_BOX(box), grid, TRUE, TRUE, 0);

	GtkWidget *off = button("_Power off", G_CALLBACK(on_poweroff), win);
	gtk_grid_attach(GTK_GRID(grid), off, 0, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), button("_HOME Menu", G_CALLBACK(on_home), win), 1, 0, 1, 1);
	gtk_grid_attach(GTK_GRID(grid), button("_Leave desktop", G_CALLBACK(on_leave), win), 0, 1, 1, 1);
	GtkWidget *cancel = gtk_button_new_with_mnemonic("_Cancel");
	gtk_widget_set_size_request(cancel, 170, 52);
	g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_widget_destroy), win);
	gtk_grid_attach(GTK_GRID(grid), cancel, 1, 1, 1, 1);

	gtk_widget_show_all(win);
	gtk_widget_grab_focus(off);
	gtk_main();
	return 0;
}
