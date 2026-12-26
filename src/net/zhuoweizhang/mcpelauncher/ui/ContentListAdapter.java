package net.zhuoweizhang.mcpelauncher.ui;

import java.util.*;
import android.content.*;
import android.content.res.*;
import android.graphics.Typeface;
import android.view.*;
import android.widget.*;

import com.wew.client.PvpTheme;

public class ContentListAdapter extends ArrayAdapter<ContentListItem> {

	private Resources mResources;

	public ContentListAdapter(Context context, int layout, List<ContentListItem> items) {
		super(context, layout, items);
		this.mResources = context.getResources();
	}

	@Override
	public View getView(int position, View convertView, ViewGroup parent) {
		TextView view = (TextView) super.getView(position, convertView, parent);
		ContentListItem item = getItem(position);
		Context ctx = getContext();
		String status = item.enabled ? "● ВКЛ   " : "○ ВЫКЛ  ";
		view.setText(status + item.toString(mResources));
		view.setTypeface(null, item.enabled ? Typeface.BOLD : Typeface.NORMAL);
		view.setTextColor(item.enabled ? PvpTheme.TEXT_PRIMARY : PvpTheme.TEXT_SECONDARY);
		view.setBackground(PvpTheme.makeCardBg(ctx, item.enabled));
		int hPad = PvpTheme.dp(ctx, 14);
		int vPad = PvpTheme.dp(ctx, 13);
		view.setPadding(hPad, vPad, hPad, vPad);
		return view;
	}
}
