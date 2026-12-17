// ==============================================================================
// localsend.cpp - LocalSend tab actions (scan, peers, transfer)
// ==============================================================================

#include "island_app.hpp"

namespace island {

const localsend::Peer* IslandApp::ls_selected_peer() {
    if (ls_peers_.empty()) return nullptr;
    for (const auto& p : ls_peers_) {
        if (p.ip == ls_selected_ip_) return &p;
    }
    ls_selected_ip_ = ls_peers_.front().ip;
    return &ls_peers_.front();
}

void IslandApp::ls_select_peer(const std::string& ip) {
    ls_selected_ip_ = ip;
    render_ls_peers();
    if (const auto* peer = ls_selected_peer()) {
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("Destino: " + peer->alias + " (" + peer->ip + ")",
              "Target: " + peer->alias + " (" + peer->ip + ")").c_str());
    }
}

void IslandApp::render_ls_peers() {
    clear_container(ls_peers_box_);
    if (ls_peers_.empty()) {
        std::string msg = ls_scanning_
            ? t("Escaneando red LAN...", "Scanning LAN...")
            : t("Abre LocalSend en tu celular/PC y pulsa Escanear", "Open LocalSend on phone/PC and click Scan");
        GtkWidget* lbl = gtk_label_new(msg.c_str());
        add_css_class(lbl, "track-sub");
        gtk_box_pack_start(GTK_BOX(ls_peers_box_), lbl, FALSE, FALSE, 2);
        gtk_widget_show_all(ls_peers_box_);
        return;
    }
    const auto* sel = ls_selected_peer();
    std::string sel_ip = sel ? sel->ip : "";
    for (const auto& peer : ls_peers_) {
        const char* icon = (peer.deviceType == "mobile") ? "󰄜" : (peer.deviceType == "headless" ? "󰓷" : "󰌢");
        auto dot = peer.ip.rfind('.');
        std::string short_ip = (dot != std::string::npos) ? peer.ip.substr(dot) : peer.ip;
        std::string lbl_txt = std::string(icon) + " " + peer.alias + " (" + short_ip + ")";
        GtkWidget* btn = gtk_button_new_with_label(lbl_txt.c_str());
        add_css_class(btn, "peer-btn");
        if (peer.ip == sel_ip) add_css_class(btn, "selected");
        std::string ip_copy = peer.ip;
        connect_clicked(btn, [this, ip_copy](GtkButton*) { ls_select_peer(ip_copy); });
        gtk_box_pack_start(GTK_BOX(ls_peers_box_), btn, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(ls_peers_box_);
}

void IslandApp::sort_ls_peers() {
    std::sort(ls_peers_.begin(), ls_peers_.end(), [](const localsend::Peer& a, const localsend::Peer& b) {
        std::string al = a.alias, bl = b.alias;
        std::transform(al.begin(), al.end(), al.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(bl.begin(), bl.end(), bl.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return (al != bl) ? (al < bl) : (a.ip < b.ip);
    });
}

void IslandApp::on_ls_peer_found(const localsend::Peer& peer) {
    bool updated = false;
    for (auto& ex : ls_peers_) {
        if (ex.ip == peer.ip) { ex = peer; updated = true; break; }
    }
    if (!updated) {
        ls_peers_.push_back(peer);
        sort_ls_peers();
    }
    if (ls_selected_ip_.empty()) ls_selected_ip_ = peer.ip;
    render_ls_peers();
    if (const auto* sel = ls_selected_peer(); sel && !ls_sending_) {
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t(std::to_string(ls_peers_.size()) + " en red · Destino: " + sel->alias + " (" + sel->ip + ")",
              std::to_string(ls_peers_.size()) + " online · Target: " + sel->alias + " (" + sel->ip + ")").c_str());
    }
}

void IslandApp::ls_scan_devices() {
    if (ls_scanning_) return;
    ls_scanning_ = true;
    gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
        t("Buscando dispositivos LocalSend en la red...", "Scanning LAN for LocalSend devices...").c_str());
    render_ls_peers();

    std::thread([this]() {
        auto found = localsend::discover_devices(
            stop_flag_,
            [this](const localsend::Peer& p) {
                main_idle([this, p]() { on_ls_peer_found(p); });
            }
        );
        main_idle([this, found = std::move(found)]() {
            ls_scanning_ = false;
            for (const auto& p : found) {
                bool ex_found = false;
                for (auto& ex : ls_peers_) if (ex.ip == p.ip) { ex = p; ex_found = true; break; }
                if (!ex_found) ls_peers_.push_back(p);
            }
            sort_ls_peers();
            render_ls_peers();
            if (const auto* sel = ls_selected_peer(); sel && !ls_peers_.empty()) {
                gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                    t(std::to_string(ls_peers_.size()) + " encontrado(s) · Destino: " + sel->alias,
                      std::to_string(ls_peers_.size()) + " found · Target: " + sel->alias).c_str());
            } else {
                gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                    t("Sin dispositivos · abre LocalSend en tu móvil o escribe su #IP abajo",
                      "No devices · open LocalSend on phone or enter its #IP below").c_str());
            }
        });
    }).detach();
}

void IslandApp::ls_send_files_direct(const std::vector<std::string>& files) {
    const auto* peer_ptr = ls_selected_peer();
    if (!peer_ptr) {
        launch_localsend(files);
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("Sin destino seleccionado · abierto en app LocalSend (" + std::to_string(files.size()) + ")",
              "No peer selected · opened in LocalSend app (" + std::to_string(files.size()) + ")").c_str());
        return;
    }
    if (ls_sending_) return;
    ls_sending_ = true;
    localsend::Peer peer = *peer_ptr;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), 0.05);
    gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
        t("Enviando a " + peer.alias + " (acepta en el dispositivo)...",
          "Sending to " + peer.alias + " (accept on device)...").c_str());

    std::string lang = lang_;
    std::thread([this, peer, files, lang]() {
        auto [ok, msg] = localsend::send_files(
            peer, files,
            [this](double frac, const std::string& fname) {
                main_idle([this, frac, fname]() {
                    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), std::clamp(frac, 0.05, 1.0));
                    if (!fname.empty()) {
                        int pct = static_cast<int>(std::clamp(frac, 0.0, 1.0) * 100.0);
                        gtk_label_set_text(GTK_LABEL(lbl_ls_info_), (fname + " (" + std::to_string(pct) + "%)").c_str());
                    }
                });
            },
            lang
        );
        main_idle([this, ok, msg]() {
            ls_sending_ = false;
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), ok ? 1.0 : 0.0);
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_), msg.c_str());
            if (hypr::has_bin("notify-send")) {
                hypr::spawn_detached({"notify-send", "-u", "low", "-a", "LocalSend", "LocalSend", msg});
            }
        });
    }).detach();
}

void IslandApp::ls_send_text_direct(const std::string& text) {
    const auto* peer_ptr = ls_selected_peer();
    if (!peer_ptr) {
        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
            t("Primero escanea y selecciona un dispositivo destino", "Scan and select a target device first").c_str());
        return;
    }
    if (ls_sending_) return;
    ls_sending_ = true;
    localsend::Peer peer = *peer_ptr;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), 0.25);
    gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
        t("Enviando texto a " + peer.alias + "...", "Sending text to " + peer.alias + "...").c_str());

    std::string lang = lang_;
    std::thread([this, peer, text, lang]() {
        auto [ok, msg] = localsend::send_text(peer, text, lang);
        main_idle([this, ok, msg]() {
            ls_sending_ = false;
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ls_progress_), ok ? 1.0 : 0.0);
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_), msg.c_str());
            if (ok) gtk_entry_set_text(GTK_ENTRY(entry_ls_text_), "");
        });
    }).detach();
}

void IslandApp::ls_send_entry_text() {
    const char* raw_c = gtk_entry_get_text(GTK_ENTRY(entry_ls_text_));
    std::string txt = hypr::trim(raw_c ? raw_c : "");
    if (txt.empty()) return;

    if (txt[0] == '#' || localsend::is_valid_ipv4(txt)) {
        if (auto target_ip = localsend::resolve_ip_or_hashtag(txt)) {
            std::string ip = *target_ip;
            gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                t("Conectando a " + ip + "...", "Connecting to " + ip + "...").c_str());
            std::thread([this, ip]() {
                auto peer = localsend::probe_peer(ip, localsend::DEFAULT_PORT, nullptr, 1500);
                main_idle([this, ip, peer]() {
                    if (peer) {
                        ls_selected_ip_ = peer->ip;
                        on_ls_peer_found(*peer);
                        gtk_entry_set_text(GTK_ENTRY(entry_ls_text_), "");
                    } else {
                        gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                            t("No responde LocalSend en " + ip + ":53317",
                              "No LocalSend response at " + ip + ":53317").c_str());
                    }
                });
            }).detach();
            return;
        }
    }
    ls_send_text_direct(txt);
}

void IslandApp::on_ls_drop(GtkSelectionData* sel_data) {
    gchar** uris = gtk_selection_data_get_uris(sel_data);
    if (!uris) return;
    std::vector<std::string> files;
    std::error_code ec;
    for (int i = 0; uris[i] != nullptr; ++i) {
        std::string u(uris[i]);
        if (u.rfind("file://", 0) == 0) {
            std::string p = url_decode(std::string_view(u).substr(7));
            if (fs::exists(p, ec)) files.push_back(std::move(p));
        }
    }
    g_strfreev(uris);
    if (!files.empty()) ls_send_files_direct(files);
}

void IslandApp::ls_pick_files() {
    modal_open_ = true;
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        t("Seleccionar archivos para LocalSend", "Select files for LocalSend").c_str(),
        nullptr,
        GTK_FILE_CHOOSER_ACTION_OPEN,
        t("_Cancelar", "_Cancel").c_str(), GTK_RESPONSE_CANCEL,
        t("_Enviar", "_Send").c_str(), GTK_RESPONSE_ACCEPT,
        nullptr
    );
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dlg), TRUE);
    g_signal_connect(dlg, "response", G_CALLBACK(+[](GtkDialog* d, gint resp, gpointer data) {
        auto* self = static_cast<IslandApp*>(data);
        std::vector<std::string> files;
        if (resp == GTK_RESPONSE_ACCEPT) {
            GSList* list = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d));
            for (GSList* l = list; l != nullptr; l = l->next) {
                if (l->data) {
                    files.emplace_back(static_cast<char*>(l->data));
                    g_free(l->data);
                }
            }
            g_slist_free(list);
        }
        gtk_widget_destroy(GTK_WIDGET(d));
        self->modal_open_ = false;
        if (!files.empty()) self->ls_send_files_direct(files);
    }), this);
    g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer data) {
        static_cast<IslandApp*>(data)->modal_open_ = false;
    }), this);
    gtk_widget_show_all(dlg);
}

void IslandApp::ls_send_clipboard() {
    std::thread([this]() {
        std::string txt;
        if (hypr::has_bin("wl-paste")) {
            auto res = hypr::run_cmd({"wl-paste", "--no-newline"});
            if (res.code == 0) txt = hypr::trim(res.out);
        }
        main_idle([this, txt]() {
            if (txt.empty()) {
                gtk_label_set_text(GTK_LABEL(lbl_ls_info_),
                    t("Portapapeles vacío o sin texto", "Clipboard is empty or not text").c_str());
            } else {
                ls_send_text_direct(txt);
            }
        });
    }).detach();
}

} // namespace island
