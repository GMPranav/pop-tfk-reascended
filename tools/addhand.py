"""Append hand written source to a unit (above the include of its generated part): python tools/addhand.py <unit> <file-with-code>"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import decomp_files
unit, code = "onyx/" + sys.argv[1], open(sys.argv[2]).read().strip("\n")
decomp_files.write_hand(unit, decomp_files.read_hand(unit) + "\n" + code + "\n")
