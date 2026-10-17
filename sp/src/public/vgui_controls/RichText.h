//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================//

#ifndef RICHTEXT_H
#define RICHTEXT_H

#ifdef _WIN32
#pragma once
#endif

#include <vgui_controls/Panel.h>
#include <utlvector.h>

namespace vgui
{

class ClickPanel;

//-----------------------------------------------------------------------------
// Purpose: Non-editable display of a rich text control
//-----------------------------------------------------------------------------
class RichText : public Panel
{
	DECLARE_CLASS_SIMPLE( RichText, Panel );

public:
	RichText(Panel *parent, const char *panelName);
	~RichText();

	// text manipulation
	virtual void SetText(const char *text);
	virtual void SetText(const wchar_t *text);
	void GetText(int offset, OUT_Z_BYTECAP(bufLenInBytes) wchar_t *buf, int bufLenInBytes);
	void GetText(int offset, OUT_Z_BYTECAP(bufLenInBytes) char *pch, int bufLenInBytes);

	// configuration
	void SetFont(HFont font);

	// inserts characters at the end of the stream
	void InsertChar(wchar_t ch);
	void InsertString(const char *text);
	void InsertString(const wchar_t *wszText);
	
	// selection
	void SelectNone();
	void SelectAllText();
	void SelectNoText();
	MESSAGE_FUNC( CutSelected, "DoCutSelected" );
	MESSAGE_FUNC( CopySelected, "DoCopySelected" );

	// sets the RichText control interactive or not (meaning you can select/copy text in the window)
	void SetPanelInteractive( bool bInteractive ){ m_bInteractive = bInteractive; }

	// sets the RichText scrollbar invisible if it's not going to be used
	void SetUnusedScrollbarInvisible( bool bInvis ){ m_bUnusedScrollbarInvis = bInvis; }

	// cursor movement
	void GotoTextStart();	// go to start of text buffer
	void GotoTextEnd();	// go to end of text buffer

	// configuration
	// sets visibility of scrollbar
	void SetVerticalScrollbar(bool state);
	// sets limit of number of characters insertable into field; set to -1 to remove maximum
	// only works with if rich-edit is NOT enabled
	void SetMaximumCharCount(int maxChars);

	// rich edit commands
	void InsertColorChange(Color col);
	// IndentChange doesn't take effect until the next newline character
	void InsertIndentChange(int pixelsIndent);
	// clickable text
	// notification that text was clicked is through "TextClicked" message
	void InsertClickableTextStart( const char *pchClickAction = NULL );
	void InsertClickableTextEnd();
	// inserts a string that needs to be scanned for urls/mailto commands to be made clickable
	void InsertPossibleURLString(const char *text, Color URLTextColor, Color normalTextColor);

	void InsertFade( float flSustain, float flLength );

	// gh: places an image inline with the text, at the current insertion point.
	// nTextureId is a vgui texture id (ISurface::CreateNewTextureID +
	// DrawSetTextureRGBA), so the caller can hand over pixels that never existed
	// as a file or a material. The image is scaled to the line height, keeping
	// nWide/nTall's aspect ratio.
	// flMaxS/flMaxT: how much of the texture the picture actually occupies. The
	// surface rounds a procedural texture up to a power of two, so a 36x36 image
	// lives in the corner of a 64x64 one; drawing the full 0..1 range would put
	// the uninitialised remainder on screen. 1.0 means the texture is all picture.
	// nWide/nTall are ONE FRAME's pixels even when the texture holds several: they
	// are the aspect ratio, and an N-times-wider number would measure and draw the
	// emote N times too wide.
	// nFrames/nFrameMs: an animated emote is one texture holding nFrames frames
	// side by side in a horizontal strip, played at nFrameMs per frame off the
	// wall clock. nFrames == 1 is a still picture and behaves exactly as before.
	// flHeightScale: this image's own height, as a multiple of the font. 0 means
	// "follow the control scale" and is what every emote uses. A picture that is
	// meant to sit at text size - a chat badge - passes 1.0 and is then immune to
	// gh_chat_emote_scale, which matters more than it sounds: see below.
	void InsertImage( int nTextureId, int nWide, int nTall, float flMaxS = 1.0f, float flMaxT = 1.0f,
					  int nFrames = 1, int nFrameMs = 0, float flHeightScale = 0.0f );
	static const wchar_t IMAGE_CHAR = 0xFFFC;	// Unicode OBJECT REPLACEMENT CHARACTER

	// gh: inline images are drawn at this multiple of the font height. 1.0 is
	// exactly the old behaviour (image height == font height); Twitch draws its
	// emotes at roughly twice the text.
	//
	// The row grows to the tallest image the control is ACTUALLY holding - still
	// uniformly for the whole control, never per row, because the only
	// line-to-line advance in this class adds one scalar per row. That
	// distinction is the whole reason images carry their own scale: before it,
	// the first image of any kind made every row of a 12,000-character history
	// grow to the control scale, so a badge at text size would have doubled the
	// chat for a player who had turned emotes off and was watching a channel
	// with no emotes at all.
	void SetInlineImageScale( float flScale );

	// The height, in real screen pixels, that an inline image is drawn at right
	// now. The emote layer asks the launcher for artwork at exactly this size,
	// so the picture is resampled once instead of twice.
	int GetInlineImagePixelHeight() const;

	// Drops every inline image this control is holding. The markers stay in the
	// text stream and simply measure zero, so the surrounding words are untouched
	// - the pictures just vanish. This is what makes freeing the textures safe:
	// nothing may still be pointing at an id that is about to be deleted.
	void ClearInlineImages();

	// The same, but only for the images whose texture id the filter accepts, so a
	// caller freeing ONE set of textures (a channel's emotes) does not also erase
	// pictures it is not freeing (chat badges, YouTube emoji) from the scrollback.
	typedef bool (*InlineImageFilter_t)( int nTextureId );
	void RemoveInlineImagesIf( InlineImageFilter_t pfnShouldRemove );

	void ResetAllFades( bool bHold, bool bOnlyExpired = false, float flNewSustain = -1.0f );

	// sets the height of the window so all text is visible.
	// used by tooltips
	void SetToFullHeight();
	int GetNumLines();

	/* CUSTOM MESSAGE HANDLING
		"SetText"
			input:	"text"	- text is set to be this string
	*/

	/* MESSAGE SENDING (to action signal targets)
		"TextChanged"	- sent when the text is edited by the user
			
		
		"TextClicked"	- sent when clickable text has been clicked on
			"text"	- the text that was clicked on
	*/

	virtual bool RequestInfo(KeyValues *outputData);
	/* INFO HANDLING
		"GetText"
			returns:
				"text" - text contained in the text box
	*/
	virtual void SetFgColor( Color color );
	virtual void SetDrawOffsets( int ofsx, int ofsy );
	bool IsScrollbarVisible();

	// sets how URL's are handled
	// if set, a "URLClicked" "url" "<data>" message will be sent to that panel
	void SetURLClickedHandler( Panel *pPanelToHandleClickMsg );

	void SetUnderlineFont( HFont font );

	bool IsAllTextAlphaZero() const;
	bool HasText() const;

	void SetDrawTextOnly();

protected:
	virtual void OnThink();
	virtual void PerformLayout();  // layout the text in the window
	virtual void ApplySchemeSettings(IScheme *pScheme);
	virtual void Paint();

	virtual void ApplySettings( KeyValues *inResourceData );
	virtual void GetSettings( KeyValues *outResourceData );
	virtual const char *GetDescription( void );
	MESSAGE_FUNC_WCHARPTR( OnSetText, "SetText", text );
	MESSAGE_FUNC( OnSliderMoved, "ScrollBarSliderMoved" ); // respond to scroll bar events
	virtual void OnKillFocus();
	virtual void OnMouseWheeled(int delta);	// respond to mouse wheel events
	virtual void OnKeyCodeTyped(KeyCode code);	//respond to keyboard events
	
	MESSAGE_FUNC_INT( OnClickPanel, "ClickPanel", index);

	virtual void OnCursorMoved(int x, int y);  // respond to moving the cursor with mouse button down
	virtual void OnMousePressed(MouseCode code); // respond to mouse down events
	virtual void OnMouseDoublePressed(MouseCode code);
	virtual void OnMouseReleased(MouseCode code);	// respond to mouse up events

	virtual void OnMouseFocusTicked(); // do while window has mouse focus
	virtual void OnCursorEntered();	 // handle cursor entering window
	virtual void OnCursorExited();	 // handle cursor exiting window

	virtual void OnMouseCaptureLost(); 
	virtual void OnSizeChanged(int newWide, int newTall);
	virtual void OnSetFocus();

	// clickable url handling
	int ParseTextStringForUrls(const char *text, int startPos, char *pchURLText, int cchURLText, char *pchURL, int cchURL, bool &clickable);
	virtual void OnTextClicked(const wchar_t *text);

#ifdef DBGFLAG_VALIDATE
	virtual void Validate( CValidator &validator, char *pchName );
#endif // DBGFLAG_VALIDATE
	
protected:
	ScrollBar			*_vertScrollBar;	// the scroll bar used in the window

private:
	int GetLineHeight();
	HFont GetDefaultFont();

	const wchar_t *ResolveLocalizedTextAndVariables( char const *pchLookup, OUT_Z_BYTECAP(outbufsizeinbytes) wchar_t *outbuf, size_t outbufsizeinbytes );
	void CheckRecalcLineBreaks();

	void GotoWordRight();	// move cursor to start of next word
	void GotoWordLeft();	// move cursor to start of prev word

	void TruncateTextStream();
	bool GetSelectedRange(int& cx0,int& cx1);
	void CursorToPixelSpace(int cursorPos, int &cx, int &cy);
	int PixelToCursorSpace(int cx, int cy);
	void AddAnotherLine(int &cx, int &cy);
	void RecalculateDefaultState(int startIndex);

	void LayoutVerticalScrollBarSlider();
	void OpenEditMenu();
	void FinishingURL(int x, int y);
	// Returns the character index the drawing should Start at
	int GetStartDrawIndex(int &lineBreakIndexIndex);
	int GetCursorLine();
	int GetClickableTextIndexStart(int startIndex); 
	void CreateEditMenu(); // create copy/cut/paste menu

	MESSAGE_FUNC_INT( MoveScrollBar, "MoveScrollBar", delta );
	MESSAGE_FUNC_INT( MoveScrollBarDirect, "MoveScrollBarDirect", delta );

	// linebreak stream functions
	void InvalidateLineBreakStream();
	void RecalculateLineBreaks();

	struct TFade
	{
		float flFadeStartTime;
		float flFadeLength;
		float flFadeSustain;
		int  iOriginalAlpha;
	};

	// gh: an inline image occupies exactly ONE character in the text stream -
	// IMAGE_CHAR, the Unicode object-replacement character. Keeping it as a real
	// character is the whole trick: line breaking, cursor positioning, selection
	// and copy all keep working on an unchanged text stream, and only the width
	// and the drawing of that single character are special-cased.
	struct TInlineImage
	{
		int textStreamIndex;
		int textureId;
		int wide;			// the picture, not the texture it sits in
		int tall;
		float maxS;			// ONE FRAME's width in texture coordinates
		float maxT;
		int frames;			// 1 = a still picture; N = a horizontal strip of N
		int frameMs;		// how long one frame is shown
		float heightScale;	// 0 = follow the control scale; > 0 = this image's own
	};
	CUtlVector<TInlineImage> m_InlineImages;

	// Image height = font height * this. 1.0 = the pre-emote behaviour.
	float m_flInlineImageScale;

	// What the row height is derived from, cached because GetLineHeight is asked
	// once per row per frame and the image list is unbounded here - the chat sets
	// maxchars -1, so it never truncates. Recomputed lazily on the next query
	// after any wholesale change to m_InlineImages, which is one place to get
	// wrong instead of one per mutation site.
	float m_flMaxFixedScale;		// tallest scale among images that carry their own
	int m_nFollowScaleImages;		// how many follow m_flInlineImageScale
	bool m_bInlineAggregatesDirty;

	// Animation bookkeeping, and the reason a control that never sees an animated
	// image pays nothing for the feature: m_nAnimMinFrameMs stays 0 unless one was
	// actually inserted, so OnThink's test is a single integer compare and never
	// even reads the clock. The tick is a double because this clock's epoch is
	// decided engine-side - an int of a Unix-epoch millisecond count overflows.
	int m_nAnimMinFrameMs;
	double m_dAnimTick;

	const TInlineImage *FindInlineImage( int textStreamIndex ) const;

	// Width of one character, honouring an image anchored at that index. Every
	// place that measures text must go through this, or the image will be drawn
	// at one width and measured at another - which shows up as drifting
	// selection and a caret that lands in the wrong place.
	int CharWidthAt( HFont font, wchar_t ch, int textStreamIndex ) const;

	// The height an inline image is drawn at. const so CharWidthAt can share it:
	// the width we measure must come from the same integer the draw uses, or the
	// pen and the caret disagree. Note this is NOT GetLineHeight() - that one
	// returns the max of text and image, which is the wrong numerator for an
	// aspect ratio.
	//
	// The one-argument form answers for an image that follows the control scale,
	// and stays what GetInlineImagePixelHeight() reports: that is the size the
	// emote layer asks the launcher to resample artwork to, and emotes are
	// exactly the images that follow the control.
	int InlineImageHeight( HFont font ) const;
	int InlineImageHeight( HFont font, const TInlineImage *pImg ) const;

	void RecomputeInlineImageAggregates();

public:
	// gh: пока строк меньше, чем помещается, они прижимаются к НИЗУ панели, а не
	// к верху.
	//
	// Так ведёт себя всякий чат: новое приходит снизу, старое уползает вверх.
	// Стандартный RichText рисует сверху вниз, и открытый чат Half-Life 2
	// выглядел как лист бумаги с одной строчкой наверху и пустотой под ней.
	//
	// Отдельным переключателем, а не поведением по умолчанию: этот же класс
	// рисует описания в меню и консоль, где прижим к низу был бы неправильным.
	void SetBottomAligned( bool bBottom );

	// gh: разрешает крутить колесом, даже когда полоса прокрутки спрятана.
	// Значение по-прежнему живёт в ней, видимой она быть не обязана.
	void SetScrollWithoutBar( bool bAllow ) { m_bScrollWithoutBar = bAllow; }

private:
	// Одно определение сдвига на отрисовку и на попадание курсора.
	int BottomAlignOffset();
	bool m_bBottomAligned;
	bool m_bScrollWithoutBar;

	// format stream - describes changes in formatting for the text stream
	struct TFormatStream
	{
		// render state
		Color color;
		int pixelsIndent;
		bool textClickable;
		CUtlSymbol m_sClickableTextAction;

		TFade fade;

		// position in TextStream that these changes take effect
		int textStreamIndex;
	};

	bool m_bResetFades;
	bool m_bInteractive;
	bool m_bUnusedScrollbarInvis;
	bool m_bAllTextAlphaIsZero;

	// data
	CUtlVector<wchar_t>   m_TextStream;		// the text in the text window is stored in this buffer
	CUtlVector<int>	   m_LineBreaks;		// an array that holds the index in the buffer to wrap lines at
	CUtlVector<TFormatStream> m_FormatStream;	// list of format changes

	bool m_bRecalcLineBreaks;

	int	_recalculateBreaksIndex;			// tells next linebreakindex index to Start recalculating line breaks	
	bool			   _invalidateVerticalScrollbarSlider;
	int                _cursorPos;			// the position in the text buffer of the blinking cursor
	bool			   _mouseSelection;		// whether we are highlighting text or not (selecting text)
	bool			   _mouseDragSelection;	// tells weather mouse is outside window and button is down so we select text
	int                _select[2];			// select[1] is the offset in the text to where the cursor is currently
											// select[0] is the offset to where the cursor was dragged to. or -1 if no drag.
	int				   _pixelsIndent;
	int				   _maxCharCount;		// max number of chars that can be in the text buffer
	HFont              _font;				// font of chars in the text buffer
	HFont			   m_hFontUnderline;
	Color			   _selectionColor;
	Color			   _selectionTextColor;	// color of the highlighted text
	bool			   _currentTextClickable;
	CUtlVector<ClickPanel *>  _clickableTextPanels;
	int				   _clickableTextIndex;
	Color				_defaultTextColor;
	int					_drawOffsetX;
	int					_drawOffsetY;

	Panel				*m_pInterior;
	PHandle				m_hPanelToHandleClickingURLs;


	// sub-controls
	Menu				*m_pEditMenu;		// cut/copy/paste popup

	char				*m_pszInitialText;	// initial text

	// saved state
	bool _recalcSavedRenderState;
	
	struct TRenderState
	{
		// rendering positions
		int x, y;
		
		// basic state
		Color textColor;
		int pixelsIndent;
		bool textClickable;

		// index into our current position in the formatting stream
		int formatStreamIndex;
	};
	TRenderState m_CachedRenderState;	// cached render state for the beginning of painting

	// updates a render state based on the formatting and color streams
	// returns true if any state changed
	bool UpdateRenderState(int textStreamPos, TRenderState &renderState);
	void CalculateFade( TRenderState &renderState );

	void GenerateRenderStateForTextStreamIndex(int textStreamIndex, TRenderState &renderState);
	int FindFormatStreamIndexForTextStreamPos(int textStreamIndex);

	// draws a string of characters with the same formatting using the current render state
	int DrawString(int iFirst, int iLast, TRenderState &renderState, HFont font);
};

} // namespace vgui


#endif // RICHTEXT_H
