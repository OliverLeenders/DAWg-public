import { createContext, useContext, useEffect, useRef, useState, type ReactNode } from 'react';
import { below, type Point } from './overlays';

// The menu headers of the top bar (docs/design/design-system.md, DS14): plain words in a row, not buttons, filled only
// under the pointer and while their menu is open. As in any menu bar, once one menu is open, moving onto another header
// opens that one instead, and Left and Right go to the neighbouring menu.

interface OpenMenu {
  label: string;
  at: Point;
}

const MenuBarContext = createContext<{ open: OpenMenu | null; setOpen: (open: OpenMenu | null) => void } | null>(null);

/** Whether a bar's menu is open, as the point it opens at, and the way to close it. */
export function useBarMenu(label: string): [at: Point | null, close: () => void] {
  const bar = useContext(MenuBarContext);
  return [bar?.open?.label === label ? bar.open.at : null, () => bar?.setOpen(null)];
}

/** A menu's word in the bar. The menu itself is drawn beside it, by whoever calls useBarMenu with the same label. */
export function MenuHeader({ label }: { label: string }) {
  const bar = useContext(MenuBarContext);
  const open = bar?.open?.label === label;
  const header = useRef<HTMLButtonElement>(null);
  // Before the menu takes the focus, so that closing it gives the focus back to this header, not to the one whose menu
  // was open before.
  useEffect(() => {
    if (open) header.current?.focus({ preventScroll: true });
  }, [open]);
  return (
    <button
      ref={header}
      type="button"
      role="menuitem"
      className={`menu-header ${open ? 'open' : ''}`}
      data-menu={label}
      aria-haspopup="menu"
      aria-expanded={open}
      onClick={(e) => bar?.setOpen(open ? null : { label, at: below(e.currentTarget) })}
    >
      {label}
    </button>
  );
}

export function MenuBar({ children }: { children: ReactNode }) {
  const [open, setOpen] = useState<OpenMenu | null>(null);
  const bar = useRef<HTMLDivElement>(null);
  const headers = () => [...(bar.current?.querySelectorAll<HTMLElement>('.menu-header') ?? [])];
  const openFrom = (header: HTMLElement) => setOpen({ label: header.dataset.menu!, at: below(header) });

  return (
    <MenuBarContext.Provider value={{ open, setOpen }}>
      <div
        ref={bar}
        role="menubar"
        className="menu-bar"
        // An open menu's backdrop covers the headers, but it and the menu are this element's in React's tree, so their
        // moves and keys arrive here.
        onPointerMove={(e) => {
          if (!open) return;
          const over = headers().find((header) => {
            const box = header.getBoundingClientRect();
            return e.clientX >= box.left && e.clientX < box.right && e.clientY >= box.top && e.clientY < box.bottom;
          });
          if (over && over.dataset.menu !== open.label) openFrom(over);
        }}
        onKeyDown={(e) => {
          const target = e.target as HTMLElement;
          const onHeader = target.classList.contains('menu-header');
          // A submenu has taken its own arrows by now; a dialog opened from a menu keeps all of its keys.
          if (e.defaultPrevented || (!open && !onHeader)) return;
          const all = headers();
          const at = all.findIndex((header) => (open ? header.dataset.menu === open.label : header === target));
          if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
            const next = all[(at + (e.key === 'ArrowRight' ? 1 : all.length - 1)) % all.length];
            if (open) openFrom(next);
            else next.focus({ preventScroll: true });
          } else if (e.key === 'ArrowDown' && !open) openFrom(all[at]);
          else return;
          e.preventDefault();
          e.stopPropagation();
        }}
      >
        {children}
      </div>
    </MenuBarContext.Provider>
  );
}
