using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Media;
using Microsoft.Win32;

namespace GenerativeIME.DictManager;

public partial class MainWindow : Window
{
    private DictFile? _current;
    private ObservableCollection<DictFile> _dicts = new();
    private bool _dirty;
    private ObservableCollection<DictEntry> _entries = new();
    private string _header = "";
    private bool _loading; // suppress dirty-marking while (re)loading
    private bool _loadingDisplay;

    public MainWindow()
    {
        InitializeComponent();
        PathHint.Text = UserDictStore.DictDir();
        ReloadDicts(true);
        LoadDisplaySettings();
    }

    private void ReloadDicts(bool selectFirst = false, string? selectPathName = null)
    {
        _dicts = UserDictStore.ListDicts();
        DictList.ItemsSource = _dicts;

        if (selectPathName != null)
        {
            var match = _dicts.FirstOrDefault(d => d.DisplayName == selectPathName);
            if (match != null)
            {
                DictList.SelectedItem = match;
            }
        }
        else if (selectFirst && _dicts.Count > 0)
        {
            DictList.SelectedItem = _dicts[0];
        }

        Status.Text = $"{_dicts.Count} 辞書";
    }

    private void DictList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_dirty && _current != null && !PromptDiscard())
        {
            return;
        }

        LoadSelected();
    }

    private void LoadSelected()
    {
        _current = DictList.SelectedItem as DictFile;

        // Detach previous entry subscriptions.
        if (_entries != null)
        {
            _entries.CollectionChanged -= Entries_CollectionChanged;
            foreach (var en in _entries)
            {
                en.PropertyChanged -= Entry_PropertyChanged;
            }
        }

        var has = _current != null;
        RenameBtn.IsEnabled = ExportBtn.IsEnabled = DeleteDictBtn.IsEnabled =
            AddRowBtn.IsEnabled = DelRowBtn.IsEnabled = EntryGrid.IsEnabled = has;

        if (!has)
        {
            EntriesTitle.Text = "辞書を選択してください";
            _entries = new ObservableCollection<DictEntry>();
            EntryGrid.ItemsSource = null;
            SetDirty(false);
            return;
        }

        _loading = true;
        try
        {
            (_header, _entries) = UserDictStore.Load(_current!.FullPath);
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"読み込みに失敗しました:\n{ex.Message}", "エラー",
                MessageBoxButton.OK, MessageBoxImage.Warning);
            _entries = new ObservableCollection<DictEntry>();
        }

        _entries.CollectionChanged += Entries_CollectionChanged;
        foreach (var en in _entries)
        {
            en.PropertyChanged += Entry_PropertyChanged;
        }

        EntryGrid.ItemsSource = _entries;
        EntriesTitle.Text = _current!.DisplayName;
        _loading = false;
        SetDirty(false);
    }

    private void Entries_CollectionChanged(object? s, NotifyCollectionChangedEventArgs e)
    {
        if (e.NewItems != null)
        {
            foreach (DictEntry en in e.NewItems)
            {
                en.PropertyChanged += Entry_PropertyChanged;
            }
        }

        if (e.OldItems != null)
        {
            foreach (DictEntry en in e.OldItems)
            {
                en.PropertyChanged -= Entry_PropertyChanged;
            }
        }

        if (!_loading)
        {
            SetDirty(true);
        }
    }

    private void Entry_PropertyChanged(object? s, PropertyChangedEventArgs e)
    {
        if (!_loading)
        {
            SetDirty(true);
        }
    }

    private void EntryGrid_CellEditEnding(object? sender, DataGridCellEditEndingEventArgs e)
    {
        if (!_loading)
        {
            SetDirty(true);
        }
    }

    private void SetDirty(bool dirty)
    {
        _dirty = dirty;
        SaveBtn.IsEnabled = dirty;
        DirtyHint.Text = dirty ? "未保存の変更があります" : "";
    }

    private bool PromptDiscard()
    {
        var r = MessageBox.Show(this, "未保存の変更があります。破棄しますか？", "確認",
            MessageBoxButton.OKCancel, MessageBoxImage.Question);
        return r == MessageBoxResult.OK;
    }

    private void Save_Click(object sender, RoutedEventArgs e)
    {
        if (_current == null)
        {
            return;
        }

        EntryGrid.CommitEdit(DataGridEditingUnit.Row, true);
        try
        {
            UserDictStore.Save(_current.FullPath, _header, _entries);
            _current.EntryCount = _entries.Count(x =>
                x.Reading.Trim().Length > 0 && x.Candidates.Trim().Trim('/').Length > 0);
            SetDirty(false);
            Status.Text = $"保存しました — {_current.DisplayName}（{_current.EntryCount} 語）。"
                          + "変更は次に開くアプリから有効になります。";
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"保存に失敗しました:\n{ex.Message}", "エラー",
                MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private void AddRow_Click(object sender, RoutedEventArgs e)
    {
        var en = new DictEntry();
        _entries.Add(en);
        EntryGrid.SelectedItem = en;
        EntryGrid.ScrollIntoView(en);
    }

    private void DelRow_Click(object sender, RoutedEventArgs e)
    {
        var sel = EntryGrid.SelectedItems.OfType<DictEntry>().ToList();
        foreach (var en in sel)
        {
            _entries.Remove(en);
        }

        if (sel.Count > 0)
        {
            SetDirty(true);
        }
    }

    private void NewDict_Click(object sender, RoutedEventArgs e)
    {
        var name = InputDialog.Show(this, "新しい辞書", "辞書の名前:", "my-dictionary");
        if (string.IsNullOrWhiteSpace(name))
        {
            return;
        }

        try
        {
            var f = UserDictStore.Create(name);
            ReloadDicts(selectPathName: f.DisplayName);
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, ex.Message, "エラー", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private void Import_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog
        {
            Title = "辞書をインポート",
            Filter = "SKK 辞書 (*.utf8;*.txt)|*.utf8;*.txt|すべてのファイル (*.*)|*.*",
            Multiselect = true
        };
        if (dlg.ShowDialog(this) != true)
        {
            return;
        }

        DictFile? last = null;
        foreach (var src in dlg.FileNames)
        {
            try
            {
                last = UserDictStore.Import(src);
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, $"{Path.GetFileName(src)} のインポートに失敗:\n{ex.Message}",
                    "エラー", MessageBoxButton.OK, MessageBoxImage.Warning);
            }
        }

        ReloadDicts(selectPathName: last?.DisplayName);
        Status.Text = "インポートしました。変更は次に開くアプリから有効になります。";
    }

    private void RenameDict_Click(object sender, RoutedEventArgs e)
    {
        if (_current == null)
        {
            return;
        }

        var name = InputDialog.Show(this, "辞書の名前を変更", "新しい名前:", _current.DisplayName);
        if (string.IsNullOrWhiteSpace(name))
        {
            return;
        }

        try
        {
            // Mutates the existing DictFile (notifies DisplayName/FullPath), so
            // the list item and any unsaved edits in the open grid are kept.
            _current.Rename(name);
            EntriesTitle.Text = _current.DisplayName;
            Status.Text = $"名前を変更しました — {_current.DisplayName}";
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, ex.Message, "エラー", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private void Export_Click(object sender, RoutedEventArgs e)
    {
        if (_current == null)
        {
            return;
        }

        var dlg = new SaveFileDialog
        {
            Title = "辞書をエクスポート",
            FileName = _current.DisplayName + ".utf8",
            Filter = "SKK 辞書 (*.utf8)|*.utf8|すべてのファイル (*.*)|*.*"
        };
        if (dlg.ShowDialog(this) != true)
        {
            return;
        }

        try
        {
            UserDictStore.Export(_current, dlg.FileName);
            Status.Text = $"エクスポートしました — {dlg.FileName}";
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, ex.Message, "エラー", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private void DeleteDict_Click(object sender, RoutedEventArgs e)
    {
        if (_current == null)
        {
            return;
        }

        var r = MessageBox.Show(this,
            $"辞書「{_current.DisplayName}」を削除しますか？この操作は元に戻せません。",
            "辞書を削除", MessageBoxButton.OKCancel, MessageBoxImage.Warning);
        if (r != MessageBoxResult.OK)
        {
            return;
        }

        try
        {
            UserDictStore.Delete(_current);
            _dirty = false;
            ReloadDicts(true);
            if (_dicts.Count == 0)
            {
                LoadSelected();
            }
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, ex.Message, "エラー", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    protected override void OnClosing(CancelEventArgs e)
    {
        if (_dirty && !PromptDiscard())
        {
            e.Cancel = true;
            return;
        }

        base.OnClosing(e);
    }

    // ===== Composition Display Settings =====

    private void LoadDisplaySettings()
    {
        ApplyDisplayConfigToUi(DisplayAttributeStore.Load());
    }

    private static string ColorModeToTag(ColorSettingMode mode) => mode switch
    {
        ColorSettingMode.Invert => "invert",
        ColorSettingMode.InvertBg => "invert_bg",
        ColorSettingMode.Fixed => "fixed",
        _ => "none"
    };

    private static ColorSettingMode TagToColorMode(string? tag) => tag?.ToLowerInvariant() switch
    {
        "invert" => ColorSettingMode.Invert,
        "invert_bg" => ColorSettingMode.InvertBg,
        "fixed" => ColorSettingMode.Fixed,
        _ => ColorSettingMode.None
    };

    private void ApplyDisplayConfigToUi(DisplayAttributeConfig cfg)
    {
        _loadingDisplay = true;
        try
        {
            SelectComboByTag(FocusTextModeCombo, ColorModeToTag(cfg.Focus.TextColorMode));
            FocusTextHex.Text = cfg.Focus.TextColorHex;
            SelectComboByTag(FocusBgModeCombo, ColorModeToTag(cfg.Focus.BgColorMode));
            FocusBgHex.Text = cfg.Focus.BgColorHex;
            SelectComboByTag(FocusUnderlineCombo, cfg.Focus.UnderlineStyle);
            FocusUnderlineBoldCheck.IsChecked = cfg.Focus.UnderlineBold;
            FocusUseUnderlineColorCheck.IsChecked = cfg.Focus.UseUnderlineColor;
            FocusUnderlineHex.Text = cfg.Focus.UnderlineColorHex;

            SelectComboByTag(InputTextModeCombo, ColorModeToTag(cfg.Input.TextColorMode));
            InputTextHex.Text = cfg.Input.TextColorHex;
            SelectComboByTag(InputBgModeCombo, ColorModeToTag(cfg.Input.BgColorMode));
            InputBgHex.Text = cfg.Input.BgColorHex;
            SelectComboByTag(InputUnderlineCombo, cfg.Input.UnderlineStyle);
            InputUnderlineBoldCheck.IsChecked = cfg.Input.UnderlineBold;
            InputUseUnderlineColorCheck.IsChecked = cfg.Input.UseUnderlineColor;
            InputUnderlineHex.Text = cfg.Input.UnderlineColorHex;

            BunsetsuBadgesCheck.IsChecked = cfg.Bunsetsu.ShowBadges;
            BunsetsuTintRotationCheck.IsChecked = cfg.Bunsetsu.TintRotation;
            BunsetsuHueStepSlider.Value = Math.Clamp(cfg.Bunsetsu.HueStepDeg, 0, 180);
            SelectComboByTag(ColorBlindModeCombo, DisplayAttributeStore.FormatColorBlindMode(cfg.Bunsetsu.ColorBlindMode));
        }
        finally
        {
            _loadingDisplay = false;
        }
        RefreshDisplayPreview();
    }

    private static void SelectComboByTag(ComboBox combo, string tag)
    {
        foreach (var item in combo.Items.OfType<ComboBoxItem>())
        {
            if (string.Equals(item.Tag as string, tag, StringComparison.OrdinalIgnoreCase))
            {
                combo.SelectedItem = item;
                return;
            }
        }
        combo.SelectedIndex = 0;
    }

    private static string GetSelectedTag(ComboBox combo)
    {
        return (combo.SelectedItem as ComboBoxItem)?.Tag as string ?? "none";
    }

    private DisplayAttributeConfig ReadDisplayConfigFromUi()
    {
        return new DisplayAttributeConfig
        {
            Focus = new SegmentDisplayStyle
            {
                TextColorMode = TagToColorMode(GetSelectedTag(FocusTextModeCombo)),
                TextColorHex = FocusTextHex.Text.Trim(),
                BgColorMode = TagToColorMode(GetSelectedTag(FocusBgModeCombo)),
                BgColorHex = FocusBgHex.Text.Trim(),
                UnderlineStyle = GetSelectedTag(FocusUnderlineCombo),
                UnderlineBold = FocusUnderlineBoldCheck.IsChecked == true,
                UseUnderlineColor = FocusUseUnderlineColorCheck.IsChecked == true,
                UnderlineColorHex = FocusUnderlineHex.Text.Trim()
            },
            Input = new SegmentDisplayStyle
            {
                TextColorMode = TagToColorMode(GetSelectedTag(InputTextModeCombo)),
                TextColorHex = InputTextHex.Text.Trim(),
                BgColorMode = TagToColorMode(GetSelectedTag(InputBgModeCombo)),
                BgColorHex = InputBgHex.Text.Trim(),
                UnderlineStyle = GetSelectedTag(InputUnderlineCombo),
                UnderlineBold = InputUnderlineBoldCheck.IsChecked == true,
                UseUnderlineColor = InputUseUnderlineColorCheck.IsChecked == true,
                UnderlineColorHex = InputUnderlineHex.Text.Trim()
            },
            Bunsetsu = new BunsetsuVisualSettings
            {
                ShowBadges = BunsetsuBadgesCheck.IsChecked == true,
                TintRotation = BunsetsuTintRotationCheck.IsChecked == true,
                HueStepDeg = Math.Clamp((int)Math.Round(BunsetsuHueStepSlider.Value), 0, 180),
                ColorBlindMode = DisplayAttributeStore.ParseColorBlindModeTag(GetSelectedTag(ColorBlindModeCombo))
            }
        };
    }

    private void DisplaySettingChanged(object sender, RoutedEventArgs e)
    {
        if (_loadingDisplay) return;
        RefreshDisplayPreview();
    }

    private void DisplaySliderChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_loadingDisplay) return;
        RefreshDisplayPreview();
    }

    private void ColorPreset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not Button { Tag: string tag }) return;
        var parts = tag.Split(':', 2);
        if (parts.Length != 2) return;
        _loadingDisplay = true;
        try
        {
            switch (parts[0])
            {
                case "FocusText": SelectComboByTag(FocusTextModeCombo, "fixed"); FocusTextHex.Text = parts[1]; break;
                case "FocusBg":   SelectComboByTag(FocusBgModeCombo, "fixed"); FocusBgHex.Text = parts[1]; break;
                case "InputText": SelectComboByTag(InputTextModeCombo, "fixed"); InputTextHex.Text = parts[1]; break;
                case "InputBg":   SelectComboByTag(InputBgModeCombo, "fixed"); InputBgHex.Text = parts[1]; break;
            }
        }
        finally
        {
            _loadingDisplay = false;
        }
        RefreshDisplayPreview();
    }

    private void RefreshDisplayPreview()
    {
        var cfg = ReadDisplayConfigFromUi();

        FocusTextHex.IsEnabled = cfg.Focus.TextColorMode == ColorSettingMode.Fixed;
        FocusBgHex.IsEnabled = cfg.Focus.BgColorMode == ColorSettingMode.Fixed;
        FocusUnderlineHex.IsEnabled = cfg.Focus.UseUnderlineColor;
        InputTextHex.IsEnabled = cfg.Input.TextColorMode == ColorSettingMode.Fixed;
        InputBgHex.IsEnabled = cfg.Input.BgColorMode == ColorSettingMode.Fixed;
        InputUnderlineHex.IsEnabled = cfg.Input.UseUnderlineColor;
        BunsetsuHueStepSlider.IsEnabled = cfg.Bunsetsu.TintRotation && cfg.Bunsetsu.ColorBlindMode == ColorBlindSupportMode.Off;
        BunsetsuHueStepLabel.Text = $"{cfg.Bunsetsu.HueStepDeg}° / 文節";

        UpdateSwatch(FocusTextSwatch, cfg.Focus.TextColorMode == ColorSettingMode.Fixed, cfg.Focus.TextColorHex);
        UpdateSwatch(FocusBgSwatch, cfg.Focus.BgColorMode == ColorSettingMode.Fixed, cfg.Focus.BgColorHex);
        UpdateSwatch(FocusUnderlineSwatch, cfg.Focus.UseUnderlineColor, cfg.Focus.UnderlineColorHex);
        UpdateSwatch(InputTextSwatch, cfg.Input.TextColorMode == ColorSettingMode.Fixed, cfg.Input.TextColorHex);
        UpdateSwatch(InputBgSwatch, cfg.Input.BgColorMode == ColorSettingMode.Fixed, cfg.Input.BgColorHex);
        UpdateSwatch(InputUnderlineSwatch, cfg.Input.UseUnderlineColor, cfg.Input.UnderlineColorHex);

        ApplyPreviewSegment(PreviewLightSeg1, PreviewLightBadge1, PreviewLightBadge1Text, cfg, slotIndex: 0, isFocused: false, isDarkApp: false);
        ApplyPreviewSegment(PreviewLightSeg2, PreviewLightBadge2, PreviewLightBadge2Text, cfg, slotIndex: 1, isFocused: true, isDarkApp: false);
        ApplyPreviewSegment(PreviewLightSeg3, PreviewLightBadge3, PreviewLightBadge3Text, cfg, slotIndex: 2, isFocused: false, isDarkApp: false);
        ApplyPreviewSegment(PreviewLightSeg4, PreviewLightBadge4, PreviewLightBadge4Text, cfg, slotIndex: 3, isFocused: false, isDarkApp: false);

        ApplyPreviewSegment(PreviewDarkSeg1, PreviewDarkBadge1, PreviewDarkBadge1Text, cfg, slotIndex: 0, isFocused: false, isDarkApp: true);
        ApplyPreviewSegment(PreviewDarkSeg2, PreviewDarkBadge2, PreviewDarkBadge2Text, cfg, slotIndex: 1, isFocused: true, isDarkApp: true);
        ApplyPreviewSegment(PreviewDarkSeg3, PreviewDarkBadge3, PreviewDarkBadge3Text, cfg, slotIndex: 2, isFocused: false, isDarkApp: true);
        ApplyPreviewSegment(PreviewDarkSeg4, PreviewDarkBadge4, PreviewDarkBadge4Text, cfg, slotIndex: 3, isFocused: false, isDarkApp: true);
    }

    private static void ApplyPreviewSegment(
        Run run,
        Border badgeBorder,
        TextBlock badgeText,
        DisplayAttributeConfig cfg,
        int slotIndex,
        bool isFocused,
        bool isDarkApp)
    {
        Color defaultFg = isDarkApp ? Color.FromRgb(0xF3, 0xF4, 0xF6) : Color.FromRgb(0x11, 0x18, 0x27);
        Color? resolvedBg;
        Color resolvedFg;
        string ulStyle;
        bool ulBold;
        Color? ulColor = null;

        var cbMode = cfg.Bunsetsu.ColorBlindMode;
        if (isFocused)
        {
            if (cbMode == ColorBlindSupportMode.Cud)
            {
                resolvedBg = Color.FromRgb(0x00, 0x5A, 0xB5);
                resolvedFg = Colors.White;
                ulStyle = "solid";
                ulBold = true;
                ulColor = Color.FromRgb(0xFF, 0xD1, 0x66);
            }
            else if (cbMode == ColorBlindSupportMode.HighContrast)
            {
                resolvedBg = Color.FromRgb(0xFF, 0xD6, 0x00);
                resolvedFg = Colors.Black;
                ulStyle = "solid";
                ulBold = true;
                ulColor = Colors.Black;
            }
            else
            {
                ApplyRunStyle(run, cfg.Focus, isDarkApp);
                resolvedBg = (run.Background as SolidColorBrush)?.Color;
                resolvedFg = (run.Foreground as SolidColorBrush)?.Color ?? defaultFg;
                if (cfg.Bunsetsu.TintRotation)
                {
                    Color focusLineColor = resolvedBg.HasValue && resolvedBg.Value.A > 0
                        ? resolvedBg.Value
                        : Color.FromRgb(0x00, 0x66, 0xCC);
                    if (isDarkApp && DisplayAttributeStore.RelativeLuminance(focusLineColor) < 0.25)
                        focusLineColor = Color.FromRgb(0x4D, 0xA3, 0xFF);
                    var pen = new Pen(new SolidColorBrush(focusLineColor), 2.4);
                    var deco = new TextDecoration(TextDecorationLocation.Underline, pen, 0, TextDecorationUnit.FontRecommended, TextDecorationUnit.FontRecommended);
                    run.TextDecorations = new TextDecorationCollection { deco };
                }
                UpdatePreviewBadge(badgeBorder, badgeText, cfg.Bunsetsu, resolvedBg, resolvedFg, isFocused: true);
                return;
            }
        }
        else
        {
            bool useRotation = cfg.Bunsetsu.TintRotation || cbMode != ColorBlindSupportMode.Off;
            if (!useRotation)
            {
                ApplyRunStyle(run, cfg.Input, isDarkApp);
                resolvedBg = (run.Background as SolidColorBrush)?.Color;
                resolvedFg = (run.Foreground as SolidColorBrush)?.Color ?? defaultFg;
                UpdatePreviewBadge(badgeBorder, badgeText, cfg.Bunsetsu, resolvedBg, resolvedFg, isFocused: false);
                return;
            }

            Color baseBg = cfg.Input.BgColorMode switch
            {
                ColorSettingMode.Invert => isDarkApp ? Colors.White : Colors.Black,
                ColorSettingMode.Fixed when DisplayAttributeStore.TryParseColor(cfg.Input.BgColorHex, out var bg) => bg,
                _ => isDarkApp ? Color.FromRgb(0x1E, 0x1E, 0x1E) : Color.FromRgb(0xF3, 0xF4, 0xF6)
            };

            Color slotBg = DisplayAttributeStore.ComputeBunsetsuSlotBg(
                baseBg, isDarkApp, slotIndex, cbMode, cfg.Bunsetsu.HueStepDeg);
            Color lineColor = DisplayAttributeStore.ComputeBunsetsuLineColor(
                baseBg, isDarkApp, slotIndex, cbMode, cfg.Bunsetsu.HueStepDeg);
            resolvedBg = slotBg;

            if (cbMode != ColorBlindSupportMode.Off)
            {
                resolvedFg = DisplayAttributeStore.BestContrastText(slotBg);
                ulStyle = (slotIndex % 2 == 0)
                    ? "solid"
                    : (cbMode == ColorBlindSupportMode.HighContrast ? "dash" : "dot");
                ulBold = cbMode == ColorBlindSupportMode.HighContrast;
                ulColor = lineColor;
            }
            else
            {
                resolvedFg = cfg.Input.TextColorMode switch
                {
                    ColorSettingMode.Invert => isDarkApp ? Colors.Black : Colors.White,
                    ColorSettingMode.InvertBg => InvertRgb(slotBg),
                    ColorSettingMode.Fixed when DisplayAttributeStore.TryParseColor(cfg.Input.TextColorHex, out var fg) => fg,
                    _ => DisplayAttributeStore.BestContrastText(slotBg)
                };
                ulStyle = string.Equals(cfg.Input.UnderlineStyle, "none", StringComparison.OrdinalIgnoreCase)
                    ? "solid"
                    : cfg.Input.UnderlineStyle;
                ulBold = false;
                ulColor = lineColor;
            }
        }

        run.Background = resolvedBg.HasValue ? new SolidColorBrush(resolvedBg.Value) : Brushes.Transparent;
        run.Foreground = new SolidColorBrush(resolvedFg);

        if (!string.Equals(ulStyle, "none", StringComparison.OrdinalIgnoreCase))
        {
            var pen = new Pen(new SolidColorBrush(ulColor ?? resolvedFg), ulBold ? 2.2 : 1.2);
            if (string.Equals(ulStyle, "dot", StringComparison.OrdinalIgnoreCase))
                pen.DashStyle = DashStyles.Dot;
            else if (string.Equals(ulStyle, "dash", StringComparison.OrdinalIgnoreCase))
                pen.DashStyle = DashStyles.Dash;
            var deco = new TextDecoration(TextDecorationLocation.Underline, pen, 0, TextDecorationUnit.FontRecommended, TextDecorationUnit.FontRecommended);
            run.TextDecorations = new TextDecorationCollection { deco };
        }
        else
        {
            run.TextDecorations = null;
        }

        UpdatePreviewBadge(badgeBorder, badgeText, cfg.Bunsetsu, resolvedBg, resolvedFg, isFocused);
    }

    private static void UpdatePreviewBadge(
        Border badgeBorder,
        TextBlock badgeText,
        BunsetsuVisualSettings bunsetsu,
        Color? segmentBg,
        Color segmentFg,
        bool isFocused)
    {
        badgeBorder.Visibility = bunsetsu.ShowBadges ? Visibility.Visible : Visibility.Collapsed;
        if (!bunsetsu.ShowBadges) return;

        Color bg = segmentBg.HasValue && segmentBg.Value.A > 0
            ? segmentBg.Value
            : (isFocused ? Color.FromRgb(0x00, 0x66, 0xCC) : Color.FromRgb(0x2B, 0x3A, 0x52));
        Color fg = segmentFg;
        bool isColorBlind = bunsetsu.ColorBlindMode != ColorBlindSupportMode.Off;
        bool isHighContrast = bunsetsu.ColorBlindMode == ColorBlindSupportMode.HighContrast;
        Color border = isFocused
            ? (isHighContrast ? Colors.Black : Colors.White)
            : (isColorBlind ? fg : Color.FromRgb(0x94, 0xA3, 0xB8));

        badgeBorder.Background = new SolidColorBrush(bg);
        badgeBorder.BorderBrush = new SolidColorBrush(border);
        badgeText.Foreground = new SolidColorBrush(fg);
    }

    private static void UpdateSwatch(Border swatch, bool enabled, string hex)
    {
        if (enabled && DisplayAttributeStore.TryParseColor(hex, out var color))
        {
            swatch.Background = new SolidColorBrush(color);
            swatch.Opacity = 1.0;
        }
        else
        {
            swatch.Background = Brushes.Transparent;
            swatch.Opacity = 0.4;
        }
    }

    private static void ApplyRunStyle(Run run, SegmentDisplayStyle style, bool isDarkApp)
    {
        Color defaultFg = isDarkApp ? Color.FromRgb(0xF3, 0xF4, 0xF6) : Color.FromRgb(0x11, 0x18, 0x27);
        Color? resolvedBg = style.BgColorMode switch
        {
            ColorSettingMode.Invert => isDarkApp ? Colors.White : Colors.Black,
            ColorSettingMode.Fixed when DisplayAttributeStore.TryParseColor(style.BgColorHex, out var bg) => bg,
            _ => null
        };
        run.Background = resolvedBg.HasValue ? new SolidColorBrush(resolvedBg.Value) : Brushes.Transparent;

        Color resolvedFg = style.TextColorMode switch
        {
            ColorSettingMode.Invert => isDarkApp ? Colors.Black : Colors.White,
            ColorSettingMode.InvertBg => InvertRgb(resolvedBg ?? (isDarkApp ? Colors.Black : Colors.White)),
            ColorSettingMode.Fixed when DisplayAttributeStore.TryParseColor(style.TextColorHex, out var fg) => fg,
            _ => defaultFg
        };
        run.Foreground = new SolidColorBrush(resolvedFg);

        if (!string.Equals(style.UnderlineStyle, "none", StringComparison.OrdinalIgnoreCase))
        {
            var ulBrush = style.UseUnderlineColor && DisplayAttributeStore.TryParseColor(style.UnderlineColorHex, out var ulColor)
                ? new SolidColorBrush(ulColor)
                : run.Foreground;
            var pen = new Pen(ulBrush, style.UnderlineBold ? 2.2 : 1.2);
            if (string.Equals(style.UnderlineStyle, "dot", StringComparison.OrdinalIgnoreCase))
                pen.DashStyle = DashStyles.Dot;
            else if (string.Equals(style.UnderlineStyle, "dash", StringComparison.OrdinalIgnoreCase))
                pen.DashStyle = DashStyles.Dash;
            var deco = new TextDecoration(TextDecorationLocation.Underline, pen, 0, TextDecorationUnit.FontRecommended, TextDecorationUnit.FontRecommended);
            run.TextDecorations = new TextDecorationCollection { deco };
        }
        else
        {
            run.TextDecorations = null;
        }
    }

    private static Color InvertRgb(Color c) => Color.FromRgb((byte)(255 - c.R), (byte)(255 - c.G), (byte)(255 - c.B));

    private void PresetDefaultDisplay_Click(object sender, RoutedEventArgs e)
    {
        ApplyDisplayConfigToUi(DisplayAttributeConfig.Default());
        Status.Text = "既定（青/黒背景）をプレビューに反映しました。「表示設定を保存」で確定します。";
    }

    private void PresetInvertedDisplay_Click(object sender, RoutedEventArgs e)
    {
        ApplyDisplayConfigToUi(DisplayAttributeConfig.InvertedAppearancePreset());
        Status.Text = "青/外観反転（自動）をプレビューに反映しました。「表示設定を保存」で確定します。";
    }

    private void PresetLegacyDisplay_Click(object sender, RoutedEventArgs e)
    {
        ApplyDisplayConfigToUi(DisplayAttributeConfig.LegacyUnderlinePreset());
        Status.Text = "従来の下線スタイルをプレビューに反映しました。「表示設定を保存」で確定します。";
    }

    private void SaveDisplay_Click(object sender, RoutedEventArgs e)
    {
        var cfg = ReadDisplayConfigFromUi();
        if ((cfg.Focus.TextColorMode == ColorSettingMode.Fixed && !DisplayAttributeStore.TryNormalizeHex(cfg.Focus.TextColorHex, out _)) ||
            (cfg.Focus.BgColorMode == ColorSettingMode.Fixed && !DisplayAttributeStore.TryNormalizeHex(cfg.Focus.BgColorHex, out _)) ||
            (cfg.Focus.UseUnderlineColor && !DisplayAttributeStore.TryNormalizeHex(cfg.Focus.UnderlineColorHex, out _)) ||
            (cfg.Input.TextColorMode == ColorSettingMode.Fixed && !DisplayAttributeStore.TryNormalizeHex(cfg.Input.TextColorHex, out _)) ||
            (cfg.Input.BgColorMode == ColorSettingMode.Fixed && !DisplayAttributeStore.TryNormalizeHex(cfg.Input.BgColorHex, out _)) ||
            (cfg.Input.UseUnderlineColor && !DisplayAttributeStore.TryNormalizeHex(cfg.Input.UnderlineColorHex, out _)))
        {
            MessageBox.Show(this, "色は #RRGGBB 形式（例: #0066CC）で入力してください。", "入力エラー",
                MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }

        try
        {
            DisplayAttributeStore.Save(cfg);
            ApplyDisplayConfigToUi(DisplayAttributeStore.Load());
            Status.Text = $"表示設定を保存しました — {DisplayAttributeStore.SettingsPath()}";
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, $"表示設定の保存に失敗しました:\n{ex.Message}", "エラー",
                MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }
}
